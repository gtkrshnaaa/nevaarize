# Task 153: Move Harness Code Examples to examples/harness

Status: done
Type: chore
Issues: harness reference scripts live under docs instead of examples

## Acceptance Criteria
- [x] Move echoHarness.nva and httpHarness.nva to examples/harness/
- [x] Update tests, packaging, docs, and task references
- [x] Verify harness tests, packaged artifact, and direct example execution
- [x] Commit and push devv and main

## Verification Evidence
- `docs/harness/echoHarness.nva` and `docs/harness/httpHarness.nva` moved with `git mv` to `examples/harness/`.
- Harness test suite passed all tests with updated paths, including protocol, jobs, Unix/HTTP transports, worker isolation, capability sandbox, invalid UTF-8, async frames, and EOF/truncation checks.
- Direct runs of both moved examples under sandbox exited with code 0.
- Package archive lists `examples/harness/echoHarness.nva` and `examples/harness/httpHarness.nva`; refreshed checksum `477fbd6d07bbd9d4b526ce436dc2bd5e3a3f62448235aff3017ab8fbb8243f96`.
