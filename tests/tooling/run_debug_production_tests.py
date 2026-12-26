#!/usr/bin/env python3
"""Verify production DAP features and deterministic sampling profiler output."""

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
PROBE = ROOT / "tests" / "tooling" / "dap_production_probe.nva"
LOOP_PROBE = ROOT / "tests" / "tooling" / "profile_loop_probe.nva"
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


class DapClient:
    def __init__(self, binary: Path, script: Path) -> None:
        self.proc = subprocess.Popen(
            [str(binary), "dap"], cwd=ROOT, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, bufsize=0,
        )
        self.buffer = bytearray()
        self.seq = 1
        self.queue: list[dict] = []
        self.script = script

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

    def read_until(self, predicate, timeout: float = 8.0) -> dict:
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

    def event(self, name: str, timeout: float = 8.0) -> dict:
        return self.read_until(lambda m: m.get("type") == "event" and m.get("event") == name, timeout)

    def initialize(self) -> dict:
        request_id = self.request("initialize", {"clientID": "nevaarize-prod", "adapterID": "nevaarize"})
        init = self.response(request_id)
        self.event("initialized")
        return init

    def launch_and_configure(self, extra: dict | None = None) -> None:
        launch_id = self.request("launch", {"program": str(self.script)})
        launch = self.response(launch_id)
        if not launch.get("success"):
            raise RuntimeError(f"launch failed: {launch}")
        if extra:
            for command, arguments in extra.items():
                rid = self.request(command, arguments)
                response = self.response(rid)
                if not response.get("success"):
                    raise RuntimeError(f"{command} failed: {response}")
        done_id = self.request("configurationDone", {})
        self.response(done_id)

    def close(self) -> int:
        try:
            rid = self.request("disconnect", {})
            self.response(rid)
        except Exception:
            pass
        try:
            return self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait(timeout=3)
            return -1


def test_dap_features(binary: Path) -> None:
    client = DapClient(binary, PROBE)
    try:
        init = client.initialize()
        caps = init.get("body", {})
        check(all(caps.get(key) is True for key in (
            "supportsConditionalBreakpoints", "supportsLogPoints",
            "supportsFunctionBreakpoints", "supportsExceptionInfoRequest",
            "supportsSetExpression", "supportsPauseRequest")),
            "DAP advertises conditional breakpoints, logpoints, function breakpoints, pause, evaluate, and exception info",
            json.dumps(caps)[:600])
        bp_id = client.request("setBreakpoints", {
            "source": {"path": str(PROBE)},
            "breakpoints": [
                {"line": 2, "condition": "a == 99"},
                {"line": 3, "logMessage": "total={total}"},
                {"line": 15},
            ],
        })
        bp = client.response(bp_id)
        check(bp.get("success") is True and len(bp.get("body", {}).get("breakpoints", [])) == 3,
              "DAP stores conditional breakpoint, logpoint, and regular breakpoint",
              json.dumps(bp)[:400])
        fb_id = client.request("setFunctionBreakpoints", {
            "breakpoints": [{"name": "compute", "condition": "a == 2"}],
        })
        fb = client.response(fb_id)
        check(fb.get("success") is True and fb.get("body", {}).get("breakpoints") == [{"verified": True}],
              "DAP setFunctionBreakpoints verifies function names", json.dumps(fb)[:300])
        client.launch_and_configure()
        stopped = client.event("stopped")
        check(stopped.get("body", {}).get("reason") == "breakpoint",
              "conditional function breakpoint stops at function entry",
              json.dumps(stopped)[:300])
        stack_id = client.request("stackTrace", {"threadId": 1})
        stack = client.response(stack_id).get("body", {}).get("stackFrames", [])
        check(bool(stack) and stack[0].get("name") == "compute" and stack[0].get("line") in (1, 2),
              "function breakpoint reports source-located compute frame",
              json.dumps(stack)[:400])

        eval_id = client.request("evaluate", {"expression": "a + b * 4", "context": "hover"})
        evaluated = client.response(eval_id)
        check(evaluated.get("success") is True and evaluated.get("body", {}).get("result") == "14",
              "bounded evaluate computes arithmetic over locals",
              json.dumps(evaluated)[:300])
        set_id = client.request("setExpression", {
            "expression": "b", "value": "10", "frameId": 1,
        })
        set_result = client.response(set_id)
        check(set_result.get("success") is True and set_result.get("body", {}).get("value") == "10",
              "setExpression updates a paused local within bounds", json.dumps(set_result)[:300])
        bad_eval_id = client.request("evaluate", {"expression": "missingName + 1", "context": "repl"})
        bad_eval = client.response(bad_eval_id)
        check(bad_eval.get("success") is False and "Undefined variable" in bad_eval.get("message", ""),
              "evaluate fails closed on undefined or unsupported expressions", json.dumps(bad_eval)[:300])
        long_eval_id = client.request("evaluate", {"expression": "a" * 1100, "context": "repl"})
        long_eval = client.response(long_eval_id)
        check(long_eval.get("success") is False, "evaluate rejects expressions beyond 1024 bytes",
              json.dumps(long_eval)[:200])

        watch_id = client.request("evaluate", {"expression": "a + b", "context": "watch"})
        watch_eval = client.response(watch_id)
        check(watch_eval.get("success") is True and watch_eval.get("body", {}).get("result") == "12",
              "watch expression evaluates over paused locals", json.dumps(watch_eval)[:300])
        scopes_id = client.request("scopes", {"frameId": 1})
        scopes = client.response(scopes_id).get("body", {}).get("scopes", [])
        check(any(scope.get("name") == "Watch" and scope.get("variablesReference") == 2
                  for scope in scopes),
              "watch scope is advertised alongside locals", json.dumps(scopes)[:300])
        watch_vars_id = client.request("variables", {"variablesReference": 2})
        watch_vars = client.response(watch_vars_id).get("body", {}).get("variables", [])
        check(any(item.get("name") == "a + b" and item.get("value") == "12" for item in watch_vars),
              "variables request expands bounded watch scope", json.dumps(watch_vars)[:300])

        cont_id = client.request("continue", {"threadId": 1})
        client.response(cont_id)
        output_event = client.event("output")
        check(output_event.get("body", {}).get("category") == "console"
              and "total=12" in output_event.get("body", {}).get("output", ""),
              "conditional logpoint fires on the executed statement",
              json.dumps(output_event)[:300])
        final_stop = client.event("stopped")
        check(final_stop.get("body", {}).get("reason") == "breakpoint",
              "conditional false breakpoint does not stop and later breakpoint hits",
              json.dumps(final_stop)[:300])
        st_id = client.request("stackTrace", {"threadId": 1})
        st_body = client.response(st_id).get("body", {})
        check(st_body.get("stackFrames") and st_body["stackFrames"][0].get("line") == 15,
              "final stop reports line 15 before final assignment", json.dumps(st_body)[:300])

        vars_id = client.request("variables", {"variablesReference": 1})
        variables = client.response(vars_id).get("body", {}).get("variables", [])
        map_item = next((item for item in variables if item.get("name") == "map"), None)
        check(map_item is not None and map_item.get("variablesReference", 0) > 1
              and len(variables) <= 64,
              "locals cap response and expose expandable container references",
              json.dumps(variables)[:500])
        if map_item and map_item.get("variablesReference", 0) > 1:
            map_vars_id = client.request("variables", {"variablesReference": map_item["variablesReference"]})
            map_vars = client.response(map_vars_id).get("body", {}).get("variables", [])
            inner = next((item for item in map_vars if item.get("name") == "inner"), None)
            check(inner is not None and inner.get("variablesReference", 0) > 1,
                  "nested map expands to bounded child reference", json.dumps(map_vars)[:400])
            if inner and inner.get("variablesReference", 0) > 1:
                inner_id = client.request("variables", {"variablesReference": inner["variablesReference"]})
                inner_vars = client.response(inner_id).get("body", {}).get("variables", [])
                check(any(item.get("name") == "k" and item.get("value") == "7" for item in inner_vars),
                      "nested variable expansion returns leaf values within depth limit",
                      json.dumps(inner_vars)[:300])
            else:
                check(False, "nested variable expansion returns leaf values within depth limit", "no inner ref")
        else:
            check(False, "nested map expands to bounded child reference", "no map ref")
            check(False, "nested variable expansion returns leaf values within depth limit", "no map ref")

        eval_map_id = client.request("evaluate", {"expression": "map.inner.k", "context": "repl"})
        eval_map = client.response(eval_map_id)
        check(eval_map.get("success") is True and eval_map.get("body", {}).get("result") == "7",
              "evaluate supports bounded member access on maps", json.dumps(eval_map)[:300])
        cont2 = client.request("continue", {"threadId": 1})
        client.response(cont2)
        if client.proc.poll() is None:
            try:
                client.event("terminated")
            except Exception:
                pass
        rc = client.close()
        check(rc == 0, "DAP production session disconnects cleanly", f"rc={rc}")
    finally:
        if client.proc.poll() is None:
            client.proc.kill()
            client.proc.wait(timeout=3)


def test_dap_pause(binary: Path, tmp: Path) -> None:
    script = tmp / "pause_probe.nva"
    script.write_text(
        "import stdlib time as tm\ni = 0\nwhile (i < 1000) {\n    tm.sleep(2)\n    i = i + 1\n}\ndone = i\n", encoding="utf-8")
    client = DapClient(binary, script)
    try:
        client.initialize()
        client.launch_and_configure()
        time.sleep(0.02)
        pause_id = client.request("pause", {"threadId": 1})
        pause = client.response(pause_id)
        if not pause.get("success"):
            check(False, "pause request stops a running script", json.dumps(pause)[:300])
            return
        stopped = client.event("stopped")
        check(stopped.get("body", {}).get("reason") in ("pause", "breakpoint"),
              "pause request transitions running script to stopped", json.dumps(stopped)[:300])
        cont_id = client.request("continue", {"threadId": 1})
        client.response(cont_id)
        try:
            client.event("terminated", timeout=3)
        except Exception:
            pass
        check(client.close() == 0, "paused DAP session closes cleanly after continue")
    finally:
        if client.proc.poll() is None:
            client.proc.kill()
            client.proc.wait(timeout=3)


def test_dap_exception(binary: Path, tmp: Path) -> None:
    script = tmp / "exception_probe.nva"
    script.write_text('throw "boom"\n', encoding="utf-8")
    client = DapClient(binary, script)
    try:
        client.initialize()
        client.launch_and_configure({
            "setExceptionBreakpoints": {"filters": ["uncaught"]},
        })
        stopped = client.event("stopped")
        check(stopped.get("body", {}).get("reason") == "exception",
              "exception filter pauses on uncaught runtime exception", json.dumps(stopped)[:300])
        info_id = client.request("exceptionInfo", {"threadId": 1})
        info = client.response(info_id)
        info_text = json.dumps(info)
        check(info.get("success") is True
              and bool(info.get("body", {}).get("details", {}).get("message"))
              and info.get("body", {}).get("breakMode") == "unhandled",
              "exceptionInfo reports bounded uncaught exception details", info_text[:300])
        cont_id = client.request("continue", {"threadId": 1})
        client.response(cont_id)
        try:
            client.event("terminated", timeout=3)
        except Exception:
            pass
        check(client.close() == 0, "exception-paused DAP session exits cleanly")
    finally:
        if client.proc.poll() is None:
            client.proc.kill()
            client.proc.wait(timeout=3)


def test_profiler(binary: Path, tmp: Path) -> None:
    json_path = tmp / "profile.json"
    svg_path = tmp / "profile.svg"
    proc = subprocess.run(
        [str(binary), "--profile-json", str(json_path), "--profile-svg", str(svg_path), str(LOOP_PROBE)],
        cwd=ROOT, capture_output=True, text=True, timeout=30)
    data: dict = {}
    for line in reversed(proc.stderr.splitlines()):
        if line.startswith('{"profile":'):
            try:
                data = json.loads(line)["profile"]
            except (json.JSONDecodeError, KeyError):
                pass
            break
    svg = svg_path.read_text(encoding="utf-8") if svg_path.is_file() else ""
    check(proc.returncode == 0 and data.get("mode") == "jit" and data.get("samples", 0) > 0
          and isinstance(data.get("symbols"), list) and data["symbols"]
          and any(item.get("name") == "burn" for item in data["symbols"])
          and isinstance(data.get("stacks"), list) and data["stacks"]
          and data.get("droppedSamples") == 0,
          "sampling profiler emits bounded JIT symbol and stack aggregation",
          proc.stderr[-500:] + " data=" + json.dumps(data)[:500])
    check(json_path.is_file() and json.loads(json_path.read_text(encoding="utf-8")) == {"profile": data},
          "profile JSON file matches deterministic schema", str(json_path))
    check(svg.startswith("<?xml") and "<svg" in svg and "Nevaarize profile: jit" in svg
          and "burn" in svg and svg.count("<rect") <= 36,
          "profile SVG flamegraph is bounded and symbol-aware", svg[:400])
    eval_proc = subprocess.run(
        [str(binary), "--profile", "--eval-oracle", str(LOOP_PROBE)],
        cwd=ROOT, capture_output=True, text=True, timeout=30)
    eval_data: dict = {}
    for line in reversed(eval_proc.stderr.splitlines()):
        if line.startswith('{"profile":'):
            try:
                eval_data = json.loads(line)["profile"]
            except json.JSONDecodeError:
                pass
            break
    check(eval_proc.returncode == 0 and eval_data.get("mode") == "eval"
          and isinstance(eval_data.get("symbols"), list) and len(eval_data.get("symbols", [])) <= 128,
          "sampling profiler also covers reference evaluator path",
          eval_proc.stderr[-400:])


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
    with tempfile.TemporaryDirectory(prefix="nva-dap-prod-") as td:
        tmp = Path(td)
        test_dap_features(binary)
        test_dap_pause(binary, tmp)
        test_dap_exception(binary, tmp)
        test_profiler(binary, tmp)
    print("=" * 80)
    print(f"Summary: {passed}/{total} production debug tooling checks passed")
    if passed == total:
        print(f"[PASS] production debug tooling suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] production debug tooling suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
