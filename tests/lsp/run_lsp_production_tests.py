#!/usr/bin/env python3
"""Verify workspace indexing, cross-file LSP features, links, formatting, and limits."""

from __future__ import annotations

import argparse
import json
import os
import select
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from urllib.parse import quote

ROOT = Path(__file__).resolve().parents[2]
passed = 0
total = 0


def check(ok: bool, name: str, detail: str = "") -> None:
    global passed, total
    total += 1
    if ok:
        passed += 1
        print(f"[PASS] {name}")
    else:
        suffix = f": {detail}" if detail else ""
        print(f"[FAIL] {name}{suffix}")


class Client:
    def __init__(self, binary: Path) -> None:
        self.proc = subprocess.Popen(
            [str(binary), "lsp"], cwd=ROOT, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, bufsize=0,
        )
        self.buffer = bytearray()
        self.next_id = 1

    def send(self, payload: dict) -> None:
        data = json.dumps(payload, separators=(",", ":")).encode("utf-8")
        assert self.proc.stdin is not None
        self.proc.stdin.write(f"Content-Length: {len(data)}\r\n\r\n".encode("ascii") + data)
        self.proc.stdin.flush()

    def _fill(self, deadline: float) -> None:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("LSP timeout")
        assert self.proc.stdout is not None
        ready, _, _ = select.select([self.proc.stdout], [], [], remaining)
        if not ready:
            raise TimeoutError("LSP stdout timeout")
        chunk = os.read(self.proc.stdout.fileno(), 65536)
        if not chunk:
            raise EOFError("LSP closed")
        self.buffer.extend(chunk)

    def read(self, timeout: float = 5.0) -> dict:
        deadline = time.monotonic() + timeout
        while b"\r\n\r\n" not in self.buffer:
            self._fill(deadline)
        split = self.buffer.find(b"\r\n\r\n")
        header = bytes(self.buffer[:split]).decode("ascii", "replace")
        del self.buffer[:split + 4]
        length = 0
        for line in header.split("\r\n"):
            if line.lower().startswith("content-length:"):
                length = int(line.split(":", 1)[1].strip())
        while len(self.buffer) < length:
            self._fill(deadline)
        body = bytes(self.buffer[:length])
        del self.buffer[:length]
        return json.loads(body.decode("utf-8"))

    def notify(self, method: str, params: dict) -> None:
        self.send({"jsonrpc": "2.0", "method": method, "params": params})

    def request(self, method: str, params: dict) -> dict:
        request_id = self.next_id
        self.next_id += 1
        self.send({"jsonrpc": "2.0", "id": request_id, "method": method, "params": params})
        while True:
            message = self.read()
            if message.get("id") == request_id:
                return message

    def close(self) -> None:
        try:
            self.request("shutdown", {})
            self.notify("exit", {})
            self.proc.wait(timeout=5)
        except Exception:
            if self.proc.poll() is None:
                self.proc.kill()
                self.proc.wait(timeout=3)


def file_uri(path: Path) -> str:
    return "file://" + quote(str(path.resolve()))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", default="./bin/nevaarize")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1

    with tempfile.TemporaryDirectory(prefix="nva-lsp-prod-") as td:
        workspace = Path(td)
        lib = workspace / "lib.nva"
        lib.write_text("function greet(name) {\n    return name\n}\n", encoding="utf-8")
        main = workspace / "main.nva"
        main_source = (
            'import "lib.nva" as lib\n'
            "value = greet(\"x\")\n"
            "print(value)\n"
        )
        main.write_text(main_source, encoding="utf-8")
        messy = workspace / "messy.nva"
        messy_source = "function messy(){\nx=1+2\nreturn x\n}\n"
        messy.write_text(messy_source, encoding="utf-8")

        client = Client(binary)
        try:
            init = client.request("initialize", {
                "processId": None,
                "rootUri": file_uri(workspace),
                "capabilities": {},
            })
            caps = init.get("result", {}).get("capabilities", {})
            check(caps.get("documentFormattingProvider") is True
                  and caps.get("documentRangeFormattingProvider") is True
                  and isinstance(caps.get("documentLinkProvider"), dict)
                  and caps.get("workspace", {}).get("workspaceFolders", {}).get("supported") is True,
                  "initialize advertises formatting, document links, and workspace folders",
                  json.dumps(caps)[:600])
            client.notify("initialized", {})

            symbols = client.request("workspace/symbol", {"query": "greet"})
            result_symbols = symbols.get("result", [])
            check(any(item.get("name") == "greet" and
                      item.get("location", {}).get("uri") == file_uri(lib)
                      for item in result_symbols),
                  "workspace symbol index finds symbols in unopened workspace files",
                  json.dumps(symbols)[:500])

            client.notify("textDocument/didOpen", {
                "textDocument": {
                    "uri": file_uri(main),
                    "languageId": "nevaarize",
                    "version": 1,
                    "text": main_source,
                }
            })
            diagnostic = client.read()
            check(diagnostic.get("method") == "textDocument/publishDiagnostics",
                  "workspace main document opens and publishes diagnostics",
                  json.dumps(diagnostic)[:300])

            refs = client.request("textDocument/references", {
                "textDocument": {"uri": file_uri(main)},
                "position": {"line": 1, "character": 9},
                "context": {"includeDeclaration": True},
            })
            locations = refs.get("result", [])
            uris = {item.get("uri") for item in locations if isinstance(item, dict)}
            check(isinstance(locations, list) and len(locations) >= 2
                  and file_uri(main) in uris and file_uri(lib) in uris,
                  "references index declarations and uses across workspace files",
                  json.dumps(refs)[:600])

            definition = client.request("textDocument/definition", {
                "textDocument": {"uri": file_uri(main)},
                "position": {"line": 1, "character": 9},
            })
            locs = definition.get("result", [])
            check(isinstance(locs, list) and locs and locs[0].get("uri") == file_uri(lib)
                  and locs[0].get("range", {}).get("start", {}).get("line") == 0,
                  "definition resolves cross-file function declaration",
                  json.dumps(definition)[:500])

            rename = client.request("textDocument/rename", {
                "textDocument": {"uri": file_uri(main)},
                "position": {"line": 1, "character": 9},
                "newName": "welcome",
            })
            changes = rename.get("result", {}).get("changes", {})
            check(file_uri(main) in changes and file_uri(lib) in changes
                  and all(edit.get("newText") == "welcome"
                          for edits in changes.values() for edit in edits),
                  "rename produces bounded cross-file workspace edits",
                  json.dumps(rename)[:600])

            links = client.request("textDocument/documentLink", {
                "textDocument": {"uri": file_uri(main)},
            })
            link_items = links.get("result", [])
            check(isinstance(link_items, list) and len(link_items) == 1
                  and link_items[0].get("target") == file_uri(lib)
                  and link_items[0].get("range", {}).get("start", {}).get("line") == 0,
                  "document links resolve local import paths",
                  json.dumps(links)[:500])

            client.notify("textDocument/didOpen", {
                "textDocument": {
                    "uri": file_uri(messy),
                    "languageId": "nevaarize",
                    "version": 1,
                    "text": messy_source,
                }
            })
            client.read()
            fmt = client.request("textDocument/formatting", {
                "textDocument": {"uri": file_uri(messy)},
                "options": {"tabSize": 4, "insertSpaces": True},
            })
            edits = fmt.get("result", [])
            check(isinstance(edits, list) and len(edits) == 1
                  and "    x=1+2" in edits[0].get("newText", "")
                  and edits[0].get("range", {}).get("start", {}).get("line") == 0,
                  "document formatting returns canonical full-document edit",
                  json.dumps(fmt)[:500])

            range_fmt = client.request("textDocument/rangeFormatting", {
                "textDocument": {"uri": file_uri(messy)},
                "range": {"start": {"line": 0, "character": 0},
                          "end": {"line": 3, "character": 0}},
                "options": {"tabSize": 4, "insertSpaces": True},
            })
            range_edits = range_fmt.get("result", [])
            check(isinstance(range_edits, list) and len(range_edits) == 1
                  and "    x=1+2" in range_edits[0].get("newText", ""),
                  "range formatting validates range and returns canonical edit",
                  json.dumps(range_fmt)[:500])

            bad_range = client.request("textDocument/rangeFormatting", {
                "textDocument": {"uri": file_uri(messy)},
                "range": {"start": {"line": 99, "character": 0},
                          "end": {"line": 120, "character": 0}},
        "options": {"tabSize": 4, "insertSpaces": True},
            })
            check(bad_range.get("error", {}).get("code") == -32602,
                  "invalid formatting range is rejected with InvalidParams",
                  json.dumps(bad_range)[:300])

            actions = client.request("textDocument/codeAction", {
                "textDocument": {"uri": file_uri(messy)},
                "range": {"start": {"line": 0, "character": 0},
                          "end": {"line": 0, "character": 1}},
                "context": {"diagnostics": []},
            })
            action_items = actions.get("result", [])
            check(any(item.get("kind") == "source.format" and
                      item.get("title") == "Format document"
                      for item in action_items),
                  "code actions include format-document source action for unformatted input",
                  json.dumps(actions)[:500])

            # Bounded workspace indexing: more files than the cap still stays bounded.
            for i in range(280):
                (workspace / f"bulk{i:03d}.nva").write_text(
                    f"struct Bulk{i:03d} {{ value }}\n", encoding="utf-8")
            # Reinitialize a new server to scan the larger workspace.
            client.close()
            client = Client(binary)
            init2 = client.request("initialize", {
                "processId": None,
                "rootUri": file_uri(workspace),
                "capabilities": {},
            })
            bulk = client.request("workspace/symbol", {"query": "Bulk"})
            bulk_items = bulk.get("result", [])
            check(init2.get("result", {}).get("capabilities", {}).get("workspaceSymbolProvider") is True
                  and isinstance(bulk_items, list) and len(bulk_items) <= 256,
                  "large workspace indexing stays bounded at documented caps",
                  f"bulk_count={len(bulk_items)}")
            client.request("shutdown", {})
            client.notify("exit", {})
            rc = client.proc.wait(timeout=5)
            check(rc == 0, "production LSP server exits cleanly after shutdown", f"rc={rc}")
        finally:
            if client.proc.poll() is None:
                client.proc.kill()
                client.proc.wait(timeout=3)

    print("=" * 80)
    print(f"Summary: {passed}/{total} production LSP checks passed")
    if passed == total:
        print(f"[PASS] production LSP suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] production LSP suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
