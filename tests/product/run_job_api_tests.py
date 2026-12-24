#!/usr/bin/env python3
"""End-to-end verification for the durable /v1/jobs product API harness."""

from __future__ import annotations

import argparse
import json
import os
import select
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SERVICE = ROOT / "services" / "jobApi" / "service.nva"
TOKEN = "test-token-176-strong-api"
SLOW_SCRIPT = 'import stdlib time as t\nt.sleep(1500)\nprint("slow-finished")\n'
HELLO_SCRIPT = 'print("hello-from-job")\n'
BURST_LINE = "0123456789abcdefghijklmnopqrstuvwxyz\n"
BURST_SCRIPT = 'for (i in Range(0, 5000)) {\n    print("0123456789abcdefghijklmnopqrstuvwxyz")\n}\n'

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


def start_service(binary: Path, store_dir: Path, port: int = 0) -> tuple[subprocess.Popen[str], int, str]:
    env = dict(os.environ)
    env.update({
        "NEVAARIZE_HTTP_BIND_ADDR": "127.0.0.1",
        "NEVAARIZE_JOB_API_TOKEN": TOKEN,
        "NEVAARIZE_JOB_API_DIR": str(store_dir),
        "NEVAARIZE_JOB_API_PORT": str(port),
        "NEVAARIZE_JOB_API_MAX_CONCURRENT": "1",
        "NEVAARIZE_JOB_API_MAX_QUEUE": "1",
        "NEVAARIZE_JOB_API_DEFAULT_TIMEOUT_MS": "8000",
        "NEVAARIZE_JOB_API_MAX_SCRIPT_BYTES": "128",
    })
    proc = subprocess.Popen(
        [str(binary), str(SERVICE)],
        cwd=ROOT,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    ready, _, _ = select.select([proc.stdout], [], [], 10)
    if not ready:
        proc.kill()
        _, err = proc.communicate(timeout=5)
        return proc, -1, f"service did not print port: {err[-800:]}"
    line = proc.stdout.readline().strip() if proc.stdout else ""
    try:
        bound = int(line)
    except ValueError:
        proc.kill()
        _, err = proc.communicate(timeout=5)
        return proc, -1, f"bad port line {line!r}: {err[-800:]}"
    return proc, bound, ""


def stop_service(proc: subprocess.Popen[str]) -> tuple[int, str, str]:
    proc.terminate()
    try:
        out, err = proc.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        out, err = proc.communicate(timeout=5)
    return proc.returncode, out, err


def http_call(port: int,
              method: str,
              path: str,
              *,
              token: str | None = TOKEN,
              auth_mode: str = "bearer",
              headers: dict[str, str] | None = None,
              body: str | None = None) -> tuple[int, dict[str, str], str]:
    request_headers = dict(headers or {})
    if token is not None:
        if auth_mode == "bearer":
            request_headers["Authorization"] = f"Bearer {token}"
        elif auth_mode == "apikey":
            request_headers["X-API-Key"] = token
    data = None
    if body is not None:
        data = body.encode("utf-8")
        request_headers.setdefault("Content-Type", "application/json")
    request = urllib.request.Request(
        f"http://127.0.0.1:{port}{path}",
        data=data,
        headers=request_headers,
        method=method,
    )
    try:
        with urllib.request.urlopen(request, timeout=5) as response:
            text = response.read().decode("utf-8")
            returned = {k.lower(): v for k, v in response.headers.items()}
            return response.status, returned, text
    except urllib.error.HTTPError as error:
        text = error.read().decode("utf-8")
        returned = {k.lower(): v for k, v in error.headers.items()}
        return error.code, returned, text


def parse_json(text: str) -> dict:
    try:
        value = json.loads(text)
        return value if isinstance(value, dict) else {}
    except json.JSONDecodeError:
        return {}


def wait_job(port: int, job_id: str, states: tuple[str, ...], timeout: float = 8.0) -> dict:
    deadline = time.monotonic() + timeout
    last: dict = {}
    while time.monotonic() < deadline:
        status, _, body = http_call(port, "GET", f"/v1/jobs/{job_id}")
        if status == 200:
            last = parse_json(body)
            if last.get("state") in states:
                return last
        time.sleep(0.05)
    return last


def write_fixture_job(store_dir: Path, job_id: str, state: str, script: str) -> None:
    jobs_dir = store_dir / "jobs"
    job_dir = jobs_dir / job_id
    job_dir.mkdir(parents=True, exist_ok=True)
    (job_dir / "script.nva").write_text(script, encoding="utf-8")
    (jobs_dir / f"{job_id}.job").write_text(
        "\n".join([
            "version=1",
            f"id={job_id}",
            f"state={state}",
            "idempotencyKey=",
            "createdAt=1700000000000",
            "startedAt=1700000000001" if state == "running" else "startedAt=0",
            "finishedAt=0",
            "exitCode=-1",
            "timeoutMs=5000",
            "maxOutputBytes=1048576",
            "cancelGraceMs=1000",
            "timedOut=0",
            "cancelled=0",
            "cancelRequested=0",
            "stdout=",
            "stderr=",
            "error=",
        ]) + "\n",
        encoding="utf-8",
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Run durable job API product tests.")
    parser.add_argument("--bin", default="./bin/nevaarize", help="Path to nevaarize binary")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1
    if not SERVICE.is_file():
        print(f"[FAIL] service not found: {SERVICE}")
        return 1

    with tempfile.TemporaryDirectory(prefix="nevaarize-product-api-") as tmp_text:
        tmp = Path(tmp_text)
        store_dir = tmp / "store"
        write_fixture_job(store_dir, "job-interrupted", "running", 'print("never")\n')
        write_fixture_job(store_dir, "job-resumed", "queued", 'print("resumed-job")\n')

        proc, port, err = start_service(binary, store_dir)
        check(port > 0, "service starts and prints bound port", err)
        if port <= 0:
            return 1
        try:
            status, _, body = http_call(port, "GET", "/healthz", token=None, auth_mode="none")
            check(status == 200 and parse_json(body).get("status") == "ok", "public /healthz returns ok", body[:300])
            status, _, body = http_call(port, "GET", "/readyz", token=None, auth_mode="none")
            check(status == 200 and parse_json(body).get("status") == "ready", "public /readyz returns ready", body[:300])

            status, _, body = http_call(port, "GET", "/v1/jobs", token=None, auth_mode="none")
            envelope = parse_json(body)
            check(status == 401 and envelope.get("error", {}).get("code") == "unauthorized" and envelope.get("requestId"),
                  "missing auth returns stable 401 error envelope with requestId", body[:300])
            status, _, body = http_call(port, "GET", "/v1/jobs", token="invalid-bearer-token")
            envelope = parse_json(body)
            check(status == 401 and envelope.get("error", {}).get("code") == "unauthorized"
                  and "invalid-bearer-token" not in body and TOKEN not in body,
                  "invalid bearer token rejected without credential echo", body[:300])
            status, headers, body = http_call(port, "GET", "/v1/jobs", auth_mode="apikey",
                                              headers={"X-Request-Id": "req-list-1"})
            check(status == 200 and headers.get("x-request-id") == "req-list-1",
                  "X-API-Key auth accepts list request and echoes requestId", body[:300])

            long_request_id = "r" * 81
            status, headers, body = http_call(
                port, "POST", "/v1/jobs",
                headers={"X-Request-Id": long_request_id},
                body="{bad json",
            )
            envelope = parse_json(body)
            returned_id = headers.get("x-request-id", "")
            check(status == 400
                  and envelope.get("error", {}).get("code") == "invalid_json"
                  and returned_id == envelope.get("requestId")
                  and returned_id != long_request_id
                  and len(returned_id) == 16
                  and all(character in "0123456789abcdef" for character in returned_id),
                  "oversized request ID is regenerated consistently in response and envelope",
                  body[:300])

            status, _, body = http_call(port, "POST", "/v1/jobs", body="{bad json")
            check(status == 400 and parse_json(body).get("error", {}).get("code") == "invalid_json",
                  "invalid JSON request body rejected with 400", body[:300])
            status, _, body = http_call(port, "POST", "/v1/jobs", body=json.dumps({"timeoutMs": 1000}))
            check(status == 400 and parse_json(body).get("error", {}).get("code") == "invalid_request",
                  "missing script rejected with 400", body[:300])
            oversized_script = 'x = "' + ("a" * 160) + '"\n'
            status, _, body = http_call(port, "POST", "/v1/jobs",
                                        body=json.dumps({"script": oversized_script}))
            check(status == 400 and parse_json(body).get("error", {}).get("code") == "invalid_script",
                  "oversized script is rejected by max script bytes limit", body[:300])

            recovered_interrupted = wait_job(port, "job-interrupted", ("failed",), timeout=3.0)
            check(recovered_interrupted.get("state") == "failed" and recovered_interrupted.get("error") == "service_restarted",
                  "interrupted running job is marked failed after restart", str(recovered_interrupted)[:300])
            recovered_resumed = wait_job(port, "job-resumed", ("succeeded",), timeout=5.0)
            check(recovered_resumed.get("stdout") == "resumed-job\n",
                  "queued job from durable store is resumed after restart", str(recovered_resumed)[:300])

            status, headers, body = http_call(
                port, "POST", "/v1/jobs",
                body=json.dumps({"script": SLOW_SCRIPT, "timeoutMs": 5000}),
            )
            slow_job = parse_json(body)
            slow_id = slow_job.get("id", "")
            check(status == 202 and slow_id.startswith("job-") and headers.get("location") == f"/v1/jobs/{slow_id}",
                  "POST /v1/jobs returns 202 with Location header", body[:300])

            wait_job(port, slow_id, ("running",), timeout=3.0)
            status, _, body = http_call(
                port, "POST", "/v1/jobs",
                body=json.dumps({"script": 'print("queued-job")\n'}),
            )
            queued_job = parse_json(body)
            queued_id = queued_job.get("id", "")
            check(status == 202 and queued_id.startswith("job-"), "second job is accepted into bounded queue", body[:300])

            status, _, body = http_call(
                port, "POST", "/v1/jobs",
                body=json.dumps({"script": 'print("overloaded")\n'}),
            )
            check(status == 429 and parse_json(body).get("error", {}).get("code") == "overloaded",
                  "full queue rejects with 429 overloaded", body[:300])

            status, _, body = http_call(port, "DELETE", f"/v1/jobs/{queued_id}")
            queued_cancelled = parse_json(body)
            check(status == 200 and queued_cancelled.get("state") == "cancelled",
                  "cancel queued job transitions immediately to cancelled", body[:300])

            status, _, body = http_call(port, "DELETE", f"/v1/jobs/{slow_id}")
            running_cancel = parse_json(body)
            check(status == 202 and running_cancel.get("cancelRequested") is True,
                  "cancel running job returns 202 with cancelRequested", body[:300])
            cancelled_slow = wait_job(port, slow_id, ("cancelled",), timeout=5.0)
            check(cancelled_slow.get("state") == "cancelled", "running job reaches cancelled state", str(cancelled_slow)[:300])

            status, headers, body = http_call(
                port, "POST", "/v1/jobs",
                headers={"Idempotency-Key": "idem-hello-1"},
                body=json.dumps({"script": HELLO_SCRIPT, "timeoutMs": 5000}),
            )
            hello_job = parse_json(body)
            hello_id = hello_job.get("id", "")
            check(status == 202 and hello_id.startswith("job-"), "submit succeeding job", body[:300])
            succeeded = wait_job(port, hello_id, ("succeeded",), timeout=5.0)
            check(succeeded.get("state") == "succeeded" and succeeded.get("stdout") == "hello-from-job\n" and succeeded.get("exitCode") == 0,
                  "worker executes script with cap mask 0 and captures stdout", str(succeeded)[:300])

            status, _, body = http_call(
                port, "POST", "/v1/jobs",
                body=json.dumps({"script": BURST_SCRIPT, "timeoutMs": 8000}),
            )
            submitted = parse_json(body)
            burst_id = submitted.get("id", "")
            check(status == 202 and burst_id.startswith("job-"), "submit burst-output job", body[:300])
            burst = wait_job(port, burst_id, ("succeeded", "failed"), timeout=8.0)
            expected_burst = BURST_LINE * 5000
            check(burst.get("state") == "succeeded" and burst.get("stdout") == expected_burst and len(burst.get("stdout", "")) == 185000,
                  "job API preserves burst output across pipe capacity without silent loss", f"state={burst.get('state')} bytes={len(burst.get('stdout', ''))} error={burst.get('error', '')}")

            status, _, body = http_call(
                port, "POST", "/v1/jobs",
                headers={"Idempotency-Key": "idem-hello-1"},
                body=json.dumps({"script": 'print("different")\n'}),
            )
            replay = parse_json(body)
            check(status == 200 and replay.get("id") == hello_id,
                  "idempotency key replays existing job with 200", body[:300])

            status, _, body = http_call(port, "GET", f"/v1/jobs/{hello_id}")
            fetched = parse_json(body)
            check(status == 200 and fetched.get("id") == hello_id and fetched.get("stdout") == "hello-from-job\n",
                  "GET /v1/jobs/<id> returns persisted job detail", body[:300])
            status, _, body = http_call(port, "GET", "/v1/jobs/job-missing")
            check(status == 404 and parse_json(body).get("error", {}).get("code") == "not_found",
                  "unknown job returns 404 not_found", body[:300])
            status, _, body = http_call(port, "GET", "/v1/jobs/..%2f..%2fetc%2fpasswd")
            check(status == 404 and parse_json(body).get("error", {}).get("code") == "not_found",
                  "encoded path traversal job ID returns 404 not_found", body[:300])

            status, _, body = http_call(port, "GET", "/v1/jobs?limit=50&offset=0")
            listing = parse_json(body)
            ids = [item.get("id") for item in listing.get("jobs", [])]
            check(status == 200 and hello_id in ids and "job-interrupted" in ids and "job-resumed" in ids and listing.get("total", 0) >= 4,
                  "GET /v1/jobs lists durable jobs with pagination metadata", body[:300])

            status, _, body = http_call(port, "GET", "/metrics", auth_mode="apikey")
            check(status == 200 and "job_api_up 1" in body and "job_api_jobs_submitted_total" in body,
                  "authenticated /metrics exposes Prometheus counters", body[:300])
            status, _, _ = http_call(port, "GET", "/metrics", token=None, auth_mode="none")
            check(status == 401, "metrics rejects unauthenticated requests")
        finally:
            first_stop = stop_service(proc)
        check(first_stop[0] == 0 and "job-api-stopped" in first_stop[2],
              "SIGTERM triggers graceful service shutdown", f"rc={first_stop[0]} err={first_stop[2][:300]}")
        check(TOKEN not in first_stop[1] and TOKEN not in first_stop[2],
              "service stdout and logs do not expose configured API token",
              f"stdout_has_token={TOKEN in first_stop[1]} stderr_has_token={TOKEN in first_stop[2]}")

        proc2, port2, err2 = start_service(binary, store_dir)
        check(port2 > 0, "service restarts against durable store", err2)
        if port2 > 0:
            try:
                status, _, body = http_call(port2, "GET", f"/v1/jobs/{hello_id}")
                restarted = parse_json(body)
                check(status == 200 and restarted.get("state") == "succeeded" and restarted.get("stdout") == "hello-from-job\n",
                      "completed job survives service restart with output intact", body[:300])
                status, _, body = http_call(port2, "GET", "/readyz", token=None, auth_mode="none")
                check(status == 200 and parse_json(body).get("status") == "ready",
                      "restarted service reports ready", body[:300])
            finally:
                second_stop = stop_service(proc2)
            check(second_stop[0] == 0, "restarted service shuts down cleanly", f"rc={second_stop[0]} err={second_stop[2][:300]}")

    print("=" * 80)
    print(f"Summary: {passed}/{total} product checks passed")
    if passed == total:
        print(f"[PASS] product suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] product suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
