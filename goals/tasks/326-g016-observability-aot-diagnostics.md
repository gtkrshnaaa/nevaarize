# Task 326: Execute G016 Production Observability and AOT Diagnostics

- Status: done
- Goal: G016
- Created: 2026-12-29T05:51:17+00:00
- Closed: 2026-12-29T05:56:00+00:00
- Commit: f0f5884

## Checklist

- [x] Fix True AOT diagnostic source fidelity (`inlineImportedModules` origin file + exact `line`/`column` on codegen failures).
- [x] Add freestanding runtime fault reporting in True AOT ELF64 binaries (structured stderr error location and `SIGSEGV`/`SIGFPE`/`SIGILL`/`SIGABRT` signal handler via Linux `rt_sigaction`).
- [x] Fix Supremacy `requestLog.nva` (both `template/supremacy` and `projects/kestrel-systems`) to use `io.AppendFile` JSONL with timestamp, requestId, method, path, status, latencyMs, and error.
- [x] Fix Supremacy `engine/errors.nva` to JSON-escape all API error fields and emit a matching correlation ID.
- [x] Add Supremacy `/healthz`, `/readyz`, and `/metrics` endpoints reporting request counts, 4xx/5xx counts, latency summary, and RSS.
- [x] Add a repeatable True AOT dry-run probe on Supremacy entrypoints recording structured `aot.unsupported` diagnostics.
- [x] Rebuild `bin/nevaarize`, run verification tests (`audit_goals.py`, AOT diagnostics test, runtime fault handler test, Supremacy unit tests), close `G016` with evidence, commit and push `devv` and `main`.
