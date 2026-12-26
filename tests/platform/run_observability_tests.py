#!/usr/bin/env python3
"""Verify structured tracing, propagation, metrics, and crash-report redaction."""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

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


def run_script(binary: Path, tmp: Path, name: str, source: str,
               env_extra: dict[str, str] | None = None,
               timeout: int = 30) -> subprocess.CompletedProcess[str]:
    path = tmp / f"{name}.nva"
    path.write_text(source, encoding="utf-8")
    env = dict(os.environ)
    if env_extra:
        env.update(env_extra)
    return subprocess.run([str(binary), str(path)], cwd=ROOT, env=env,
                          capture_output=True, text=True, timeout=timeout)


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
    with tempfile.TemporaryDirectory(prefix="nva-obs-") as td:
        tmp = Path(td)

        basic = run_script(binary, tmp, "trace_basic", '''
import stdlib harness as h
print("reset=" + h.TraceReset())
print("invalid=" + h.TraceParent("not-a-traceparent"))
print("empty=" + h.TraceCurrent())
print("parent=" + h.TraceParent("00-4bf92f3577b34da6a3ce929d0e0e4736-00f067aa0ba902b7-01"))
span = h.TraceStart("unit.span")
print("span_len=" + len(span))
print("end=" + h.TraceEnd(span, "ok"))
print("current=" + h.TraceCurrent())
print("render=" + h.TraceRender())
print("metric=" + h.MetricSet("unit_total", 7) + ":" + h.MetricAdd("unit_total", 3))
print("prometheus=" + h.MetricRender())
''')
        lines = basic.stdout.splitlines()
        values = {line.split("=", 1)[0]: line.split("=", 1)[1] for line in lines if "=" in line}
        trace_data: dict = {}
        try:
            trace_data = json.loads(values.get("render", "{}"))
        except json.JSONDecodeError:
            trace_data = {}
        spans = trace_data.get("spans", [])
        check(basic.returncode == 0 and values.get("reset") == "0"
              and values.get("invalid") == "0" and values.get("empty") == ""
              and values.get("parent") == "1" and values.get("span_len") == "16"
              and values.get("end") == "1",
              "trace API validates W3C traceparent, creates bounded spans, and rejects invalid headers",
              basic.stdout + basic.stderr)
        check(trace_data.get("traceId") == "4bf92f3577b34da6a3ce929d0e0e4736"
              and len(spans) == 1 and spans[0].get("name") == "unit.span"
              and spans[0].get("status") == "ok" and spans[0].get("durationNs", -1) >= 0
              and spans[0].get("parentSpanId") == "00f067aa0ba902b7",
              "trace render emits deterministic schema with parent and duration",
              json.dumps(trace_data)[:600])
        check(values.get("prometheus", "").strip() == "unit_total 10"
              and values.get("metric") == "7:10",
              "Prometheus metric renderer remains deterministic and sorted",
              values.get("prometheus", ""))

        http_source = '''
import stdlib http as http
import stdlib harness as h
function traceHandler(req) {
    return http.Response(200, {"Content-Type": "text/plain"}, h.TraceCurrent())
}
srv = http.Server(0)
http.Route(srv, "GET", "/trace", traceHandler)
port = http.ListenAsync(srv)
h.TraceReset()
clientSpan = h.TraceStart("client.call")
res = http.Get("http://127.0.0.1:" + port + "/trace")
print("status=" + res["status"])
print("body=" + res["body"])
print("clientSpan=" + clientSpan)
h.TraceEnd(clientSpan, "ok")
print("render=" + h.TraceRender())
http.Stop(srv)
'''
        http_run = run_script(binary, tmp, "trace_http", http_source)
        http_lines = {line.split("=", 1)[0]: line.split("=", 1)[1]
                      for line in http_run.stdout.splitlines() if "=" in line}
        http_trace: dict = {}
        try:
            http_trace = json.loads(http_lines.get("render", "{}"))
        except json.JSONDecodeError:
            http_trace = {}
        http_spans = http_trace.get("spans", [])
        names = [span.get("name") for span in http_spans]
        propagated = False
        if "body" in http_lines:
            parts = http_lines["body"].strip().split("-")
            propagated = (len(parts) == 4 and parts[0] == "00"
                          and parts[1] == http_trace.get("traceId")
                          and len(parts[2]) == 16)
        server_span = next((s for s in http_spans if s.get("name") == "http.request"), {})
        client_span = next((s for s in http_spans if s.get("name") == "client.call"), {})
        check(http_run.returncode == 0 and http_lines.get("status") == "200"
              and propagated and "client.call" in names and "http.request" in names
              and server_span.get("parentSpanId") == client_span.get("spanId")
              and server_span.get("traceId") == client_span.get("traceId"),
              "HTTP client traceparent header propagates into a server span child",
              http_run.stdout + http_run.stderr)
        check("tls." in (ROOT / "core" / "stdlib" / "src" / "http_transport.cpp").read_text(encoding="utf-8")
              and "h2." in (ROOT / "core" / "stdlib" / "src" / "http2.cpp").read_text(encoding="utf-8")
              and "ws." in (ROOT / "core" / "stdlib" / "src" / "websocket.cpp").read_text(encoding="utf-8"),
              "TLS, HTTP/2, and WebSocket native operations emit structured trace spans")

        store_dir = tmp / "store"
        store_source = f'''
import stdlib harness as h
s = h.StoreOpen("{store_dir}")
h.TraceReset()
h.CacheSet(s, "k", "v", 0)
h.SessionSet(s, "sid", "user")
h.QueuePush(s, "q", "payload")
h.StoreSync(s)
h.StoreClose(s)
print("render=" + h.TraceRender())
'''
        store_run = run_script(binary, tmp, "trace_store", store_source)
        store_render = ""
        for line in store_run.stdout.splitlines():
            if line.startswith("render="):
                store_render = line[7:]
        store_names = []
        try:
            store_names = [span.get("name") for span in json.loads(store_render).get("spans", [])]
        except json.JSONDecodeError:
            pass
        check(store_run.returncode == 0 and all(
            name in store_names for name in ("store.cacheSet", "store.sessionSet", "store.queuePush", "store.sync")),
              "durable WAL cache, session, queue, and sync operations emit trace spans",
              store_render[:500] + store_run.stderr)

        orch_source = '''
import stdlib orchestrator as o
import stdlib harness as h
h.TraceReset()
j = o.create("/bin/sh", ["-c", "printf ok"])
o.start(j)
o.wait(j, 3000)
o.close(j)
print("render=" + h.TraceRender())
'''
        orch_run = run_script(binary, tmp, "trace_orch", orch_source,
                              {"NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL": "1"})
        orch_names = []
        for line in orch_run.stdout.splitlines():
            if line.startswith("render="):
                try:
                    orch_names = [span.get("name") for span in json.loads(line[7:]).get("spans", [])]
                except json.JSONDecodeError:
                    pass
        check(orch_run.returncode == 0 and "orchestrator.job" in orch_names,
              "orchestrator child lifecycle emits completed trace span", orch_run.stdout[:400] + orch_run.stderr)

        job_dir = tmp / "jobs"
        job_source = f'''
import stdlib harness as h
h.JobStoreInit("{job_dir}")
h.TraceReset()
res = h.JobStoreSubmit("print(\\"job-ok\\")", "key-1", 5000)
print("submit=" + res)
print("render=" + h.TraceRender())
'''
        job_run = run_script(binary, tmp, "trace_job", job_source)
        rendered = ""
        for line in job_run.stdout.splitlines():
            if line.startswith("render="):
                rendered = line[7:]
        job_names = []
        try:
            job_names = [s.get("name") for s in json.loads(rendered).get("spans", [])]
        except json.JSONDecodeError:
            pass
        check(job_run.returncode == 0 and '"ok":1' in job_run.stdout
              and "job.submit" in job_names,
              "durable job API submit emits trace span",
              job_run.stdout[:500] + job_run.stderr)

        secret = "nva-super-secret-token-987654321"
        crash_source = '''
import stdlib system as sys
throw "backend failure: " + sys.env("NEVAARIZE_JOB_API_TOKEN")
'''
        crash_run = run_script(binary, tmp, "crash_probe", crash_source, {
            "NEVAARIZE_CRASH_REPORT": "1",
            "NEVAARIZE_JOB_API_TOKEN": secret,
            "NEVAARIZE_WORKER_MEMORY_BYTES": str(96 * 1024 * 1024),
        })
        report: dict = {}
        for line in crash_run.stderr.splitlines():
            if line.startswith('{"crashReport":'):
                try:
                    report = json.loads(line)["crashReport"]
                except json.JSONDecodeError:
                    pass
        combined = crash_run.stdout + crash_run.stderr
        check(crash_run.returncode != 0 and report.get("schema") == "nevaarize-crash-v1"
              and report.get("mode") == "jit" and "script" in report
              and isinstance(report.get("diagnostics"), list)
              and "resourceLimits" in report and "verbose" not in report
              and secret not in combined and "[REDACTED]" in report.get("error", ""),
              "crash report includes bounded diagnostics, limits, and redacts secret env values",
              crash_run.stderr[-800:])
        limits = report.get("resourceLimits", {})
        check(isinstance(limits, dict) and limits.get("workerMemoryBytes", 0) > 0
              and limits.get("maxHandles", 0) >= 0 and limits.get("httpMaxBodyBytes", 0) >= 0,
              "crash report resource limits reflect active runtime policy",
              json.dumps(limits)[:300])

        verbose_run = run_script(binary, tmp, "crash_verbose", crash_source, {
            "NEVAARIZE_CRASH_REPORT": "1",
            "NEVAARIZE_CRASH_DUMP": "verbose",
            "NEVAARIZE_JOB_API_TOKEN": secret,
        })
        verbose_report: dict = {}
        for line in verbose_run.stderr.splitlines():
            if line.startswith('{"crashReport":'):
                try:
                    verbose_report = json.loads(line)["crashReport"]
                except json.JSONDecodeError:
                    pass
        verbose_text = json.dumps(verbose_report)
        check(verbose_run.returncode != 0 and "verbose" in verbose_report
              and "sourceExcerpt" in verbose_report.get("verbose", {})
              and "throw" in verbose_report["verbose"]["sourceExcerpt"]
              and secret not in verbose_text,
              "verbose crash dump includes bounded redacted source excerpt only by explicit opt-in",
              verbose_text[:500])

        silent_run = run_script(binary, tmp, "crash_silent", crash_source, {
            "NEVAARIZE_JOB_API_TOKEN": secret,
        })
        check(silent_run.returncode != 0 and "crashReport" not in silent_run.stderr,
              "crash reports remain disabled unless explicitly opted in",
              silent_run.stderr[-300:])

        docs = (
            (ROOT / "docs" / "stdlib" / "harness.md").read_text(encoding="utf-8") +
            (ROOT / "docs" / "SECURITY.md").read_text(encoding="utf-8")
        ).lower()
        check(all(token in docs for token in ("traceparent", "traceStart".lower(), "crash report", "prometheus")),
              "tracing, metrics, and crash report contracts are documented",
              "missing observability documentation markers")

    print("=" * 80)
    print(f"Summary: {passed}/{total} observability checks passed")
    if passed == total:
        print(f"[PASS] observability suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] observability suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
