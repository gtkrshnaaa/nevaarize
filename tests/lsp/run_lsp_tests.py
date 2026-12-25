#!/usr/bin/env python3
"""Deterministic Language Server Protocol verification for Nevaarize."""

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
        suffix = f": {detail}" if detail else ""
        print(f"[FAIL] {name}{suffix}")


class LspClient:
    def __init__(self, binary: Path) -> None:
        self.proc = subprocess.Popen(
            [str(binary), "lsp"],
            cwd=ROOT,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            bufsize=0,
        )
        self.buffer = bytearray()
        self.next_id = 1

    def send(self, payload: dict) -> None:
        data = json.dumps(payload, separators=(",", ":"), ensure_ascii=True).encode("utf-8")
        frame = f"Content-Length: {len(data)}\r\n\r\n".encode("ascii") + data
        assert self.proc.stdin is not None
        self.proc.stdin.write(frame)
        self.proc.stdin.flush()

    def _fill(self, deadline: float) -> None:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("timed out waiting for LSP message")
        assert self.proc.stdout is not None
        ready, _, _ = select.select([self.proc.stdout], [], [], remaining)
        if not ready:
            raise TimeoutError("timed out waiting for LSP stdout")
        chunk = os.read(self.proc.stdout.fileno(), 65536)
        if not chunk:
            raise EOFError("LSP server closed stdout")
        self.buffer.extend(chunk)

    def read(self, timeout: float = 5.0) -> dict:
        deadline = time.monotonic() + timeout
        while b"\r\n\r\n" not in self.buffer:
            self._fill(deadline)
        separator = self.buffer.find(b"\r\n\r\n")
        header = bytes(self.buffer[:separator]).decode("ascii", "replace")
        del self.buffer[:separator + 4]
        length = None
        for line in header.split("\r\n"):
            if line.lower().startswith("content-length:"):
                length = int(line.split(":", 1)[1].strip())
        if length is None:
            raise ValueError(f"missing Content-Length in {header!r}")
        while len(self.buffer) < length:
            self._fill(deadline)
        body = bytes(self.buffer[:length])
        del self.buffer[:length]
        return json.loads(body.decode("utf-8"))

    def notify(self, method: str, params: dict) -> None:
        self.send({"jsonrpc": "2.0", "method": method, "params": params})

    def request(self, method: str, params: dict) -> int:
        request_id = self.next_id
        self.next_id += 1
        self.send({"jsonrpc": "2.0", "id": request_id, "method": method, "params": params})
        return request_id

    def wait_exit(self, timeout: float = 5.0) -> int:
        assert self.proc.stdin is not None
        try:
            self.proc.stdin.close()
        except OSError:
            pass
        try:
            return self.proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait(timeout=3)
            return -1

    def close(self) -> None:
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait(timeout=3)


def main() -> int:
    parser = argparse.ArgumentParser(description="Run Nevaarize LSP tests.")
    parser.add_argument("--bin", default="./bin/nevaarize", help="Path to nevaarize binary")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1

    help_proc = subprocess.run([str(binary), "--help"], cwd=ROOT, capture_output=True,
                               text=True, timeout=15)
    check(
        help_proc.returncode == 0 and "lsp" in help_proc.stdout.lower(),
        "CLI help advertises the lsp server command",
        help_proc.stderr[:300],
    )

    client = LspClient(binary)
    try:
        request_id = client.request("initialize", {
            "processId": None,
            "rootUri": None,
            "capabilities": {},
        })
        response = client.read()
        result = response.get("result", {})
        capabilities = result.get("capabilities", {})
        sync = capabilities.get("textDocumentSync", {})
        check(
            response.get("id") == request_id
            and isinstance(sync, dict)
            and sync.get("openClose") is True
            and sync.get("change") == 2
            and capabilities.get("hoverProvider") is True
            and "completionProvider" in capabilities
            and result.get("serverInfo", {}).get("name") == "nevaarize",
            "initialize advertises sync, completion, hover, and server info",
            json.dumps(response)[:500],
        )
        client.notify("initialized", {})

        valid_uri = "file:///tmp/nevaarize-lsp-valid.nva"
        valid_source = "value = 1\nprint(value)\n"
        client.notify("textDocument/didOpen", {
            "textDocument": {
                "uri": valid_uri,
                "languageId": "nevaarize",
                "version": 1,
                "text": valid_source,
            }
        })
        response = client.read()
        params = response.get("params", {})
        check(
            response.get("method") == "textDocument/publishDiagnostics"
            and params.get("uri") == valid_uri
            and params.get("diagnostics") == [],
            "didOpen with valid source publishes empty diagnostics",
            json.dumps(response)[:500],
        )

        invalid_uri = "file:///tmp/nevaarize-lsp-invalid.nva"
        invalid_source = "value = \"unterminated\n"
        client.notify("textDocument/didOpen", {
            "textDocument": {
                "uri": invalid_uri,
                "languageId": "nevaarize",
                "version": 1,
                "text": invalid_source,
            }
        })
        response = client.read()
        diagnostics = response.get("params", {}).get("diagnostics", [])
        diagnostic_ok = False
        if diagnostics:
            first = diagnostics[0]
            start = first.get("range", {}).get("start", {})
            diagnostic_ok = (
                response.get("method") == "textDocument/publishDiagnostics"
                and response.get("params", {}).get("uri") == invalid_uri
                and any(item.get("severity") == 1 for item in diagnostics)
                and first.get("source") == "nevaarize"
                and bool(first.get("message"))
                and "\x1b" not in first.get("message", "")
                and isinstance(start.get("line"), int)
                and start.get("line", -1) >= 0
                and isinstance(start.get("character"), int)
                and start.get("character", -1) >= 0
            )
        check(
            diagnostic_ok,
            "didOpen with invalid source publishes cleaned error diagnostics with ranges",
            json.dumps(response)[:600],
        )

        client.notify("textDocument/didChange", {
            "textDocument": {"uri": invalid_uri, "version": 2},
            "contentChanges": [{"text": "value = 2\nprint(value)\n"}],
        })
        response = client.read()
        check(
            response.get("method") == "textDocument/publishDiagnostics"
            and response.get("params", {}).get("uri") == invalid_uri
            and response.get("params", {}).get("diagnostics") == [],
            "didChange clears diagnostics after fixing the document",
            json.dumps(response)[:500],
        )

        hover_uri = "file:///tmp/nevaarize-lsp-hover.nva"
        hover_source = "import stdlib math as m\nprint(m.Sqrt(4))\n"
        client.notify("textDocument/didOpen", {
            "textDocument": {
                "uri": hover_uri,
                "languageId": "nevaarize",
                "version": 1,
                "text": hover_source,
            }
        })
        client.read()
        request_id = client.request("textDocument/hover", {
            "textDocument": {"uri": hover_uri},
            "position": {"line": 0, "character": 15},
        })
        response = client.read()
        content = response.get("result") or {}
        hover_value = content.get("contents", {}).get("value", "")
        check(
            response.get("id") == request_id
            and content.get("contents", {}).get("kind") == "markdown"
            and "standard library module" in hover_value
            and "math" in hover_value
            and content.get("range", {}).get("start", {}).get("line") == 0,
            "hover returns markdown help and range for stdlib module names",
            json.dumps(response)[:500],
        )

        completion_uri = "file:///tmp/nevaarize-lsp-completion.nva"
        completion_source = "import stdlib json as j\nj.ParseJSONString(\"{}\")\n"
        client.notify("textDocument/didOpen", {
            "textDocument": {
                "uri": completion_uri,
                "languageId": "nevaarize",
                "version": 1,
                "text": completion_source,
            }
        })
        client.read()
        request_id = client.request("textDocument/completion", {
            "textDocument": {"uri": completion_uri},
            "position": {"line": 1, "character": 2},
        })
        response = client.read()
        items = (response.get("result") or {}).get("items", [])
        labels = {item.get("label") for item in items}
        check(
            response.get("id") == request_id
            and "pointerget" in labels
            and "mergepatch" in labels
            and "parsejsonstring" in labels,
            "completion resolves module alias methods after dot",
            json.dumps(response)[:600],
        )

        with tempfile.TemporaryDirectory(prefix="nevaarize-lsp-imports-") as tmp_dir:
            import_root = Path(tmp_dir)
            (import_root / "imported.nva").write_text(
                "function configuredValue() {\n    return 41\n}\n",
                encoding="utf-8",
            )
            local_uri = (import_root / "main.nva").as_uri()
            local_source = (
                'import "imported.nva" as localMod\n'
                "print(localMod.configuredValue())\n"
            )
            client.notify("textDocument/didOpen", {
                "textDocument": {
                    "uri": local_uri,
                    "languageId": "nevaarize",
                    "version": 1,
                    "text": local_source,
                }
            })
            response = client.read()
            check(
                response.get("method") == "textDocument/publishDiagnostics"
                and response.get("params", {}).get("uri") == local_uri
                and response.get("params", {}).get("diagnostics") == [],
                "didOpen resolves relative local imports from file URIs",
                json.dumps(response)[:600],
            )

        client.notify("textDocument/didClose", {
            "textDocument": {"uri": invalid_uri},
        })
        response = client.read()
        close_ok = (
            response.get("method") == "textDocument/publishDiagnostics"
            and response.get("params", {}).get("uri") == invalid_uri
            and response.get("params", {}).get("diagnostics") == []
        )
        request_id = client.request("textDocument/hover", {
            "textDocument": {"uri": invalid_uri},
            "position": {"line": 0, "character": 0},
        })
        response = client.read()
        check(
            close_ok
            and response.get("id") == request_id
            and response.get("result") is None,
            "didClose publishes empty diagnostics and removes the document",
            json.dumps(response)[:500],
        )

        request_id = client.request("workspace/unknown", {})
        response = client.read()
        check(
            response.get("id") == request_id
            and response.get("error", {}).get("code") == -32601,
            "unknown request returns JSON-RPC method-not-found error",
            json.dumps(response)[:400],
        )

        request_id = client.request("shutdown", {})
        response = client.read()
        shutdown_ok = response.get("id") == request_id and response.get("result") is None
        client.notify("exit", {})
        exit_code = client.wait_exit()
        check(
            shutdown_ok and exit_code == 0,
            "shutdown returns null result and exit notification exits cleanly",
            f"shutdown={shutdown_ok} exit={exit_code}",
        )
    except Exception as exc:
        print(f"[FAIL] LSP session error: {exc}")
    finally:
        client.close()

    print("=" * 80)
    print(f"Summary: {passed}/{total} LSP checks passed")
    if passed == total:
        print(f"[PASS] LSP suite: {passed}/{total} checks passed")
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
