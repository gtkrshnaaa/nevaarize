#!/usr/bin/env python3
"""Verify DAP debugger server, deterministic profiler, and JIT image disassembler."""

from __future__ import annotations

import argparse
import json
import os
import re
import select
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROBE = ROOT / "tests" / "tooling" / "dap_probe.nva"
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


class DapClient:
    def __init__(self, binary: Path) -> None:
        self.proc = subprocess.Popen(
            [str(binary), "dap"], cwd=ROOT, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, bufsize=0,
        )
        self.buffer = bytearray()
        self.seq = 1
        self.queue: list[dict] = []

    def send(self, payload: dict) -> None:
        data = json.dumps(payload, separators=(",", ":")).encode("utf-8")
        assert self.proc.stdin is not None
        self.proc.stdin.write(f"Content-Length: {len(data)}\r\n\r\n".encode("ascii") + data)
        self.proc.stdin.flush()

    def request(self, command: str, arguments: dict | None = None) -> int:
        request_id = self.seq
        self.seq += 1
        payload = {"seq": request_id, "type": "request", "command": command}
        if arguments is not None:
            payload["arguments"] = arguments
        self.send(payload)
        return request_id

    def _read_message(self, timeout: float = 5.0) -> dict:
        deadline = time.monotonic() + timeout
        while b"\r\n\r\n" not in self.buffer:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError("DAP header timeout")
            assert self.proc.stdout is not None
            ready, _, _ = select.select([self.proc.stdout], [], [], remaining)
            if not ready:
                raise TimeoutError("DAP stdout timeout")
            chunk = os.read(self.proc.stdout.fileno(), 65536)
            if not chunk:
                raise EOFError("DAP closed")
            self.buffer.extend(chunk)
        split = self.buffer.find(b"\r\n\r\n")
        header = bytes(self.buffer[:split]).decode("ascii", "replace")
        del self.buffer[:split + 4]
        length = 0
        for line in header.split("\r\n"):
            if line.lower().startswith("content-length:"):
                length = int(line.split(":", 1)[1].strip())
        while len(self.buffer) < length:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError("DAP body timeout")
            assert self.proc.stdout is not None
            ready, _, _ = select.select([self.proc.stdout], [], [], remaining)
            if not ready:
                raise TimeoutError("DAP body stdout timeout")
            chunk = os.read(self.proc.stdout.fileno(), 65536)
            if not chunk:
                raise EOFError("DAP closed")
            self.buffer.extend(chunk)
        body = bytes(self.buffer[:length])
        del self.buffer[:length]
        return json.loads(body.decode("utf-8"))

    def read_until(self, predicate, timeout: float = 5.0) -> dict:
        for message in self.queue:
            if predicate(message):
                self.queue.remove(message)
                return message
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            message = self._read_message(deadline - time.monotonic())
            if predicate(message):
                return message
            self.queue.append(message)
        raise TimeoutError("DAP message predicate timeout")

    def response(self, request_seq: int) -> dict:
        return self.read_until(lambda m: m.get("type") == "response" and m.get("request_seq") == request_seq)

    def event(self, name: str) -> dict:
        return self.read_until(lambda m: m.get("type") == "event" and m.get("event") == name)


def main() -> int:
    parser = argparse.ArgumentParser(description="Run Nevaarize debug tooling tests.")
    parser.add_argument("--bin", default="./bin/nevaarize")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1

    # Profiler
    profile = subprocess.run([str(binary), "--profile", str(PROBE)], cwd=ROOT,
                             capture_output=True, text=True, timeout=20)
    profile_line = next((line for line in reversed(profile.stderr.splitlines())
                         if line.startswith('{"profile":')), "")
    try:
        profile_data = json.loads(profile_line).get("profile", {})
    except json.JSONDecodeError:
        profile_data = {}
    check(profile.returncode == 0 and profile_data.get("mode") == "jit"
          and profile_data.get("wallNs", -1) >= 0 and profile_data.get("peakRssKb", 0) > 0
          and profile_data.get("codeBytes", 0) > 0 and profile_data.get("functions", 0) >= 1,
          "profiler emits deterministic JSON schema with compile and memory metrics",
          f"rc={profile.returncode} err={profile.stderr[-400:]}")

    profile_eval = subprocess.run([str(binary), "--profile", "--eval-oracle", str(PROBE)],
                                  cwd=ROOT, capture_output=True, text=True, timeout=20)
    check(profile_eval.returncode == 0 and '"mode":"eval"' in profile_eval.stderr,
          "profiler reports evaluator mode", profile_eval.stderr[-300:])

    # Disassembler
    dump = subprocess.run([str(binary), "--dump-asm", str(PROBE)], cwd=ROOT,
                          capture_output=True, text=True, timeout=20)
    hex_lines = [line for line in dump.stderr.splitlines()
                 if re.match(r"^[0-9a-f]{16}: ", line)]
    check(dump.returncode == 0 and "JIT image bytes=" in dump.stderr and len(hex_lines) > 0
          and re.search(r"bytes=\d+ functions=\d+", dump.stderr) is not None,
          "JIT disassembler emits deterministic byte rows and size metadata",
          dump.stderr[:400])
    check("; span " in dump.stderr and " line " in dump.stderr,
          "JIT disassembler includes source span annotations", dump.stderr[-300:])

    # DAP server
    client = DapClient(binary)
    try:
        init_id = client.request("initialize", {"clientID": "nevaarize-test", "adapterID": "nevaarize"})
        init = client.response(init_id)
        client.event("initialized")
        check(init.get("success") is True and
              init.get("body", {}).get("supportsConfigurationDoneRequest") is True,
              "DAP initialize advertises capabilities", json.dumps(init)[:400])

        launch_id = client.request("launch", {"program": str(PROBE)})
        launch = client.response(launch_id)
        check(launch.get("success") is True, "DAP launch accepts program path", json.dumps(launch)[:300])

        bp_id = client.request("setBreakpoints", {
            "source": {"path": str(PROBE)},
            "breakpoints": [{"line": 2 }],
        })
        bp = client.response(bp_id)
        check(bp.get("success") is True and bp.get("body", {}).get("breakpoints") == [
                  {"verified": True, "line": 2}],
              "DAP setBreakpoints verifies requested line", json.dumps(bp)[:300])

        cfg_id = client.request("configurationDone", {})
        cfg = client.response(cfg_id)
        stopped = client.event("stopped")
        check(cfg.get("success") is True and stopped.get("body", {}).get("reason") == "breakpoint",
              "DAP breakpoint stops execution", json.dumps(stopped)[:300])

        st_id = client.request("stackTrace", {"threadId": 1})
        stack = client.response(st_id)
        frames = stack.get("body", {}).get("stackFrames", [])
        check(bool(frames) and frames[0].get("name") == "add" and frames[0].get("line") == 2
              and str(PROBE) == frames[0].get("source", {}).get("path"),
              "DAP stackTrace reports source-located frame", json.dumps(stack)[:400])

        scopes_id = client.request("scopes", {"frameId": 1})
        scopes = client.response(scopes_id)
        check(bool(scopes.get("body", {}).get("scopes")), "DAP scopes exposes locals",
              json.dumps(scopes)[:300])

        vars_id = client.request("variables", {"variablesReference": 1})
        variables = client.response(vars_id).get("body", {}).get("variables", [])
        names = {item.get("name") for item in variables}
        check("a" in names and "b" in names and len(variables) <= 64,
              "DAP variables returns bounded local snapshot", json.dumps(variables)[:400])

        next_id = client.request("next", {"threadId": 1})
        client.response(next_id)
        step_stopped = client.event("stopped")
        check(step_stopped.get("body", {}).get("reason") == "step",
              "DAP next steps to next source statement", json.dumps(step_stopped)[:300])

        vars2_id = client.request("variables", {"variablesReference": 1})
        vars2 = client.response(vars2_id).get("body", {}).get("variables", [])
        check(any(item.get("name") == "sum" and item.get("value") == "5" for item in vars2),
              "DAP variable inspection reflects stepped assignment", json.dumps(vars2)[:400])

        cont_id = client.request("continue", {"threadId": 1})
        cont = client.response(cont_id)
        terminated = client.event("terminated")
        check(cont.get("success") is True and cont.get("body", {}).get("allThreadsContinued") is True
              and terminated.get("event") == "terminated",
              "DAP continue resumes to terminated event", json.dumps(cont)[:300])

        disc_id = client.request("disconnect", {})
        client.response(disc_id)
        check(client.proc.wait(timeout=5) == 0, "DAP server exits cleanly on disconnect")
    finally:
        if client.proc.poll() is None:
            client.proc.kill()
            client.proc.wait(timeout=3)

    print("=" * 80)
    print(f"Summary: {passed}/{total} debug tooling checks passed")
    if passed == total:
        print(f"[PASS] debug tooling suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] debug tooling suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
