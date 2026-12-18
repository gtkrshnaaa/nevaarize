---
id: "185"
title: "Add Language Server Protocol diagnostics, completion, and hover support"
type: "feature"
status: "done"
created_at: "2026-12-18"
updated_at: "2026-12-18"
---

# [Feature] Add Language Server Protocol diagnostics, completion, and hover support

## Description
Add a native `nevaarize lsp` command implementing an editor-agnostic Language Server Protocol server over stdin/stdout with content-length framing, live diagnostics from the existing validator, stdlib-aware completions, module/keyword/builtin hover help, clean lifecycle handling, and deterministic protocol tests.

## Acceptance Criteria
- [x] `nevaarize lsp` starts a framed JSON-RPC 2.0 LSP server over stdin/stdout with bounded message sizes, header validation, clean error responses, and exit lifecycle handling; `nevaarize --help` and docs advertise the command
- [x] `initialize` advertises full-sync document changes, completion, and hover capabilities; `shutdown` and `exit` terminate with valid results and exit code 0 after proper shutdown
- [x] `textDocument/didOpen`, `didChange`, and `didClose` publish diagnostics using `GrammarChecker`, convert 1-based validator positions to 0-based LSP ranges, strip ANSI formatting from syntax errors, and map error/warning/perf levels to LSP severities
- [x] `textDocument/hover` returns markdown help for stdlib module names, built-in functions, keywords, and identifiers; `textDocument/completion` filters keyword/builtin/module items and provides stdlib method completions for `moduleAlias.` prefixes resolved from `import stdlib <module> as <alias>` lines
- [x] `tests/lsp/run_lsp_tests.py` verifies initialize capabilities, valid/invalid diagnostics, didChange clearing, hover, module method completion, unknown method error, and shutdown/exit behavior over real framed stdio
- [x] `scripts/test.sh lsp`, `all`, and `verify` include the suite; README, docs/EDITORS.md, internals testing plan, embedded terminal docs, CLI usage, and verification counts are updated
- [x] Targeted suites, language hygiene, and full `./scripts/test.sh verify` pass; work committed atomically and pushed to `devv` and `main`

## Verification Evidence
- `core/include/lsp.hpp`, `lsp_transport.hpp`, `lsp_protocol.hpp` and `core/src/lsp*.cpp` implement a framed JSON-RPC 2.0 server with Content-Length parsing, duplicate/missing/invalid header rejection, a 16 MiB body limit, parse and method-not-found errors, `initialize` capabilities, full-sync document lifecycle, live `GrammarChecker` diagnostics with zero-based ranges and ANSI-free messages, markdown hover, and module-alias-aware stdlib completion.
- `core/include/grammar.hpp` and `core/src/grammar_registry.cpp` expose sorted stdlib module and method catalogs for tooling without changing grammar semantics; `core/src/main.cpp` dispatches `nevaarize lsp`, rejects stray arguments, and documents the command in usage text.
- `tests/lsp/run_lsp_tests.py` passed `9/9` real framed-stdio checks covering CLI help, initialize capabilities, valid and invalid diagnostics with cleaned ranges, `didChange` clearing, stdlib module hover, alias method completion, unknown-method errors, and clean shutdown/exit.
- Documentation updated across `README.md`, `docs/EDITORS.md`, `docs/internals/testing-and-hardening-plan.md`, embedded terminal docs in `core/src/docs_platform.cpp` and `core/src/docs_language.cpp`, and `scripts/test.sh` command wiring.
- Targeted checks: `./scripts/test.sh lsp` passed `9/9`; `./scripts/test.sh docs` passed docs `68/68` and language hygiene `3/3`; `python3 tests/docs/run_language_hygiene.py` passed `3/3`.
- Full `./scripts/test.sh verify` passed: docs `68/68`, language hygiene `3/3`, installer `31/31`, backlog `5/5` (`245/245`), validator `42/42`, orchestrator `17/17`, sandbox `8/8`, stdlib expansion `10/10`, JSON property `2/2`, performance benchmark `2/2`, packaging `9/9`, lsp `9/9`, product `28/28`, adequacy `100/100`, stability `118/118`, backend `32/32`, differential `10000/10000`, failure injection `10/10` plus ASan `4/4`, TSan `6/6`, invariants green, examples `1266/1266` across release/stress-GC/ASan/UBSan, plus fuzzing, Valgrind, resolver, adversarial, and dependency policy gates.
- Working tree cleaned after verification (`tests/fuzz/corpus_*` removed, `examples/verification_report.txt` restored).

## Context / Notes
- LSP implementation is split into transport, protocol/feature helpers, and server dispatch files to keep focused units; no external dependencies or grammar syntax changes are introduced.
- JSON parsing uses the existing in-tree JSON parser and JSON responses are emitted with a dedicated escaping helper, avoiding standard-output logging in server mode.
- Language hygiene rules apply to all new code and docs: English only, zero em dashes, zero emoji-like code points.
