#!/usr/bin/env python3
"""Verify extended LSP navigation, editing, symbols, signatures, tokens, and actions."""

from __future__ import annotations

import argparse
import json
import os
import select
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
passed = 0
total = 0


def check(condition: bool, name: str, detail: str = "") -> None:
    global passed, total
    total += 1
    if condition:
        passed += 1
        print(f"[PASS] {name}")
    else:
        print(f"[FAIL] {name}: {detail}" if detail else f"[FAIL] {name}")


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
        frame = f"Content-Length: {len(data)}\r\n\r\n".encode("ascii") + data
        assert self.proc.stdin is not None
        self.proc.stdin.write(frame)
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


def main() -> int:
    parser = argparse.ArgumentParser(description="Run Nevaarize extended LSP tests.")
    parser.add_argument("--bin", default="./bin/nevaarize")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1

    source = (
        "function add(a, b) {\n"
        "    result = a + b\n"
        "    return result\n"
        "}\n"
        "struct Point {\n"
        "    x,\n"
        "    y\n"
        "}\n"
        "value = add(1, 2)\n"
        "print(value)\n"
    )
    uri = "file:///tmp/nevaarize-lsp-extended.nva"
    client = Client(binary)
    try:
        init = client.request("initialize", {"processId": None, "rootUri": None, "capabilities": {}})
        caps = init.get("result", {}).get("capabilities", {})
        check(caps.get("textDocumentSync", {}).get("change") == 2
              and caps.get("definitionProvider") is True
              and caps.get("referencesProvider") is True
              and caps.get("renameProvider") is True
              and caps.get("documentSymbolProvider") is True
              and caps.get("workspaceSymbolProvider") is True
              and "signatureHelpProvider" in caps
              and "semanticTokensProvider" in caps
              and caps.get("codeActionProvider") is True,
              "initialize advertises extended LSP capabilities", json.dumps(caps)[:600])
        client.notify("initialized", {})

        client.notify("textDocument/didOpen", {
            "textDocument": {"uri": uri, "languageId": "nevaarize", "version": 1, "text": source}
        })
        diag = client.read()
        check(diag.get("method") == "textDocument/publishDiagnostics"
              and diag.get("params", {}).get("diagnostics") == [],
              "extended fixture opens with clean diagnostics", json.dumps(diag)[:300])

        def position(line: int, character: int) -> dict:
            return {"textDocument": {"uri": uri}, "position": {"line": line, "character": character}}

        definition = client.request("textDocument/definition", position(8, 8))
        locations = definition.get("result", [])
        check(isinstance(locations, list) and locations
              and locations[0].get("uri") == uri
              and locations[0].get("range", {}).get("start", {}).get("line") == 0,
              "go-to-definition resolves function declaration", json.dumps(definition)[:400])

        references = client.request("textDocument/references", position(0, 10))
        ref_locations = references.get("result", [])
        check(isinstance(ref_locations, list) and len(ref_locations) >= 2,
              "references returns declaration and call occurrences", json.dumps(references)[:400])

        rename = client.request("textDocument/rename", {
            "textDocument": {"uri": uri}, "position": {"line": 8, "character": 8}, "newName": "sum"
        })
        changes = rename.get("result", {}).get("changes", {}).get(uri, [])
        check(len(changes) >= 2 and all(edit.get("newText") == "sum" for edit in changes),
              "rename produces WorkspaceEdit for all occurrences", json.dumps(rename)[:400])

        symbols = client.request("textDocument/documentSymbol", {"textDocument": {"uri": uri}})
        names = [item.get("name") for item in symbols.get("result", [])]
        check("add" in names and "Point" in names,
              "document symbols include functions and structs", json.dumps(symbols)[:400])

        workspace = client.request("workspace/symbol", {"query": "add"})
        check(any(item.get("name") == "add" for item in workspace.get("result", [])),
              "workspace symbols filter open documents", json.dumps(workspace)[:400])

        signature = client.request("textDocument/signatureHelp", position(8, 14))
        signatures = signature.get("result", {}).get("signatures", [])
        check(signatures and "add" in signatures[0].get("label", "")
              and len(signatures[0].get("parameters", [])) == 2,
              "signature help returns function parameters", json.dumps(signature)[:400])

        tokens = client.request("textDocument/semanticTokens/full", {"textDocument": {"uri": uri}})
        data = tokens.get("result", {}).get("data", [])
        check(len(data) > 0 and len(data) % 5 == 0,
              "semantic tokens returns delta-encoded token stream", json.dumps(tokens)[:300])

        healthy_actions = client.request("textDocument/codeAction", {
            "textDocument": {"uri": uri}, "range": {"start": {"line": 0, "character": 0}, "end": {"line": 0, "character": 1}},
            "context": {"diagnostics": []}
        })
        check(healthy_actions.get("result") == [],
              "code actions return empty list for clean source", json.dumps(healthy_actions)[:300])

        typo_uri = "file:///tmp/nevaarize-lsp-typo.nva"
        client.notify("textDocument/didOpen", {
            "textDocument": {"uri": typo_uri, "languageId": "nevaarize", "version": 1,
                             "text": "functiontion add(a) {\n    return a\n}\n"}
        })
        client.read()
        actions = client.request("textDocument/codeAction", {
            "textDocument": {"uri": typo_uri},
            "range": {"start": {"line": 0, "character": 0}, "end": {"line": 0, "character": 4}},
            "context": {"diagnostics": []}
        })
        check(actions.get("result") and actions["result"][0].get("kind") == "quickfix",
              "code actions offer quickfix for typo declaration", json.dumps(actions)[:400])

        client.notify("textDocument/didChange", {
            "textDocument": {"uri": uri, "version": 2},
            "contentChanges": [{
                "range": {"start": {"line": 8, "character": 8}, "end": {"line": 8, "character": 11}},
                "text": "sum"
            }]
        })
        changed_diag = client.read()
        refs = client.request("textDocument/references", position(8, 8))
        check(changed_diag.get("method") == "textDocument/publishDiagnostics"
              and isinstance(refs.get("result"), list) and len(refs["result"]) == 1,
              "incremental didChange applies ranged edit before next query",
              json.dumps(changed_diag)[:200] + " " + json.dumps(refs)[:200])

        unknown = client.request("textDocument/notARealMethod", {})
        check(unknown.get("error", {}).get("code") == -32601,
              "unknown request still returns MethodNotFound", json.dumps(unknown)[:300])
        client.request("shutdown", {})
        client.notify("exit", {})
        rc = client.proc.wait(timeout=5)
        check(rc == 0, "extended LSP shuts down cleanly", f"rc={rc}")
    finally:
        if client.proc.poll() is None:
            client.proc.kill()
            client.proc.wait(timeout=3)

    print("=" * 80)
    print(f"Summary: {passed}/{total} extended LSP checks passed")
    if passed == total:
        print(f"[PASS] extended LSP suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] extended LSP suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
