# Public Language Engine Bug Catalog (Defensive Study)

## Purpose and Ethics

This document catalogs publicly disclosed programming language, compiler, and runtime engine bug classes so that Nevaarize can systematically harden its own implementation against recurring engineering pitfalls.

- **Defensive scope only**: every entry records a generalized failure pattern derived from public disclosures, security advisories, post-mortems, and academic or industry compiler research (such as CVE/NVD categories, GitHub Security Advisories, differential fuzzing findings, and AI-assisted auditing reports).
- **Zero copied exploits or code**: no third-party proof-of-concept exploits, proprietary test harnesses, or restrictively licensed source code are copied into this repository.
- **Self-testing only**: every regression test written from this catalog is authored from scratch in `.nva` and executed strictly against Nevaarize (`-grammar`, `--eval-oracle`, native `JIT`, and freestanding `True AOT`).

## High-Priority Bug Classes and Nevaarize Mapping

### 1. Memory Safety and Lifetime Faults

| Bug Class | Public Ecosystem Pattern | Nevaarize Surface | Defensive Check |
| :--- | :--- | :--- | :--- |
| Use-after-free (UAF) | Core interpreter/VM engines (e.g., PHP, JS/Python C-extension boundaries) holding stale pointers after container mutation or early unwind. | Smart hybrid pointers (`*T`, `&T`), freelist slabs in JIT and True AOT, GC root scanning. | Verify static `mem.useAfterMove`, `mem.maybeMovedUse`, `mem.moveInLoop`, `mem.danglingBorrow` plus ASan/LSan and stress-GC runs. |
| Double-free on error/unwind | Returning or throwing before clearing ownership flags causes duplicate deallocation of heap cells or native handles. | Early `return`, `throw`/`try`/`catch`/`finally` with active `*T` cells, `buffer`/`baremetal`/`io` handle cleanup. | Author unwind-path tests combining `*T` ownership and exceptions across all 4 modes. |
| Dangling reference / stack escape | Returning a pointer or borrow referencing a stack-allocated slot or temporary expression. | `&local` returns, nested block borrows, closures capturing moved bindings. | Enforce fail-closed `mem.danglingBorrow` identically in `-grammar`, JIT, True AOT, and `nevaarize lsp`. |
| Uninitialized memory read | Reading freshly allocated slab/buffer bytes before writing all fields. | Freelist slab reuse (JIT `16B..4KB`, AOT O(1) slab), `stdlib baremetal` regions, struct initialization. | Run UBSan/Valgrind/ASan on allocation-heavy loops and verify zero-initialization contracts. |

### 2. Type Confusion and Value Representation

| Bug Class | Public Ecosystem Pattern | Nevaarize Surface | Defensive Check |
| :--- | :--- | :--- | :--- |
| Tagged-value / boxing confusion | Dynamic/JIT engines (e.g., V8, SpiderMonkey, PHP Zend, LuaJIT) treating an integer/pointer payload as the wrong type tag after speculative optimization. | 16-byte dual-word JIT slots (`[+0..+7]` payload, `[+8..+15]` tag `0..10`), `any` <-> typed boundaries. | Cross-check `--jit-no-opt`, optimized JIT, `--eval-oracle`, and True AOT on mixed dynamic/typed calls. |
| Container element kind mismatch | Mutating or spreading arrays/maps with heterogeneous elements causing out-of-type reads in specialized loops. | `MAP_LITERAL`, `array<T>`, `[...a]`, `{...m}`, `arr.map`/`arr.filter`, `x in arr`. | Keep regression tests covering empty, int, float, string, bool, struct, and mixed literals in JIT and AOT. |
| Signed/unsigned & integer width truncation | Treating 64-bit integers as 32-bit offsets or ignoring negative values during indexing/slicing. | Negative indexing (`arr[-1]`), slicing (`s[a:b]`), hex literals (`0x...`), array length math. | Fuzz boundary indices (`-len-1`, `-1`, `0`, `len`, `INT64_MAX`, `INT64_MIN`). |
| Floating-point NaN / -0.0 / Inf edge cases | Compiler constant folding violating IEEE-754 rules for `NaN != NaN`, `-0.0`, or overflow to `Inf`. | Optimizer constant folding, JIT XMM fast paths, `stdlib math`, `stdlib json` (rejects NaN/Inf). | Verify strict IEEE-754 parity between `--eval-oracle`, `--jit-no-opt`, JIT, and AOT. |

### 3. Lexer, Parser, and Codegen Logic Flaws

| Bug Class | Public Ecosystem Pattern | Nevaarize Surface | Defensive Check |
| :--- | :--- | :--- | :--- |
| Excessive recursion / stack exhaustion | Deeply nested expressions, blocks, or JSON payloads crashing compiler/parser call stacks (e.g., CPython/JS/JSON parsers). | `parser.cpp`, `NEVAARIZE_MAX_PARSE_DEPTH`, `NEVAARIZE_JSON_MAX_DEPTH`, `NEVAARIZE_MAX_CALL_DEPTH`. | Feed nested AST and JSON depth bombs and require deterministic fail-closed error exits (zero segfaults). |
| String/escape mis-parsing | Ambiguous escape sequences, embedded NUL bytes, or CRLF/LF normalization mismatches allowing parser/runtime divergence. | `\xNN` hex escapes, `"""..."""`, `'''...'''`, raw `r`-strings, `f`-strings, `stdinLines()`. | Test invalid escapes (`\xZZ`), escaped triple quotes, NUL bytes, and CRLF streams across lexer, JIT, and AOT. |
| Miscompilation / register-allocator clobber | Native compilers and JITs clobbering live caller-saved registers across helper calls, fixups, or loop exits (e.g., LLVM/GCC/Cranelift/JIT bugs). | JIT linear-scan register allocation, GPR/XMM pinning, AOT `callFixups` and REX encoding bytes. | Run `--verify-jit` and the `64/64` True AOT parity suite on deeply nested calls, branches, and loops. |
| Optimizer invariant violation | Dead-code elimination or LICM hoisting an expression with side effects or trap potential out of a guarded block (e.g., Rust/GCC/Clang optimizer bugs). | `astOptimizer.cpp`, `astLicm.cpp`, `optimizer.cpp`, `--ir-opt`. | Differential-test `--ir-opt` against `--eval-oracle` and `--jit-no-opt`. |

### 4. Standard Library, Security, and Concurrency

| Bug Class | Public Ecosystem Pattern | Nevaarize Surface | Defensive Check |
| :--- | :--- | :--- | :--- |
| ReDoS / catastrophic regex backtracking | Unbounded regex engines hanging CPU on adversarial nested quantifiers. | `stdlib regex` (`regex_engine.cpp`). | Enforce explicit step budgets and test nested quantifier inputs for bounded termination. |
| Command injection / runaway subprocess | Unbounded shell execution or unsanitized environment inheritance in scripting runtimes. | `stdlib system` (`capture`, `runProcess` default `30000` ms timeout), `stdlib orchestrator`. | Verify scrubbed child environments, rlimits, process-group cleanup, and timeout termination. |
| W^X violation / arbitrary exec memory | Mapping writable and executable memory simultaneously (`PROT_WRITE \| PROT_EXEC`). | `stdlib baremetal` (`mmapExec`, `protectRx`, `protectRw`, `callFn0`..`callFn4`). | Confirm `PROT_WRITE \| PROT_EXEC` is deterministically rejected and trampolines return `0` if not RX. |
| HTTP request smuggling / framing mismatch | Disagreeing on `Content-Length`, `Transfer-Encoding`, or header parsing between server and proxy. | `stdlib http`, `http_client.cpp`, `http2.cpp`, `stdlib websocket`. | Keep strict framing, bounded header/body size caps, and malformed request regression tests. |
| Data race / cross-thread arena corruption | Sharing mutable GC-tracked graphs across worker threads without synchronization or cloning. | `async function`, `await`, `task<T>`, `stdlib lock`. | Run `tests/concurrency/` under ThreadSanitizer (TSan) and verify isolated worker exception propagation. |
| Path traversal / non-atomic file corruption | Writing source/state files in place without temp-file + `fsync` + rename, or allowing unguarded path escapes. | `stdlib io` (`WriteFileAtomic`), `stdlib edit` (18 atomic methods), `CAP_FS_READ`/`CAP_FS_WRITE`. | Test denied capabilities fail closed and atomic edits preserve CRLF/LF on failure or success. |

### 5. Cross-Engine Differential Parity (Meta-Rule)

Modern compiler auditing (including differential fuzzing and AI-assisted property-based testing) repeatedly shows that **silent divergence between two execution tiers** hides the hardest bugs. For Nevaarize, every program accepted by `-grammar` must agree on exit code and observable byte output across:

1. Reference AST evaluator (`--eval-oracle`)
2. Unoptimized JIT (`--jit-no-opt`)
3. Optimized native JIT (default)
4. Freestanding static ELF64 AOT (`nevaarize build`, where supported by the feature contract)

## Maintenance Workflow

When a new public language-engine bug class is reported:

1. Summarize the generalized root cause here (no exploit code or copied proprietary tests).
2. Map it to the affected Nevaarize component(s) and existing test suite.
3. Write a minimal original `.nva` regression test reproducing the pattern against Nevaarize.
4. Run `-grammar`, `--eval-oracle`, `JIT`, and `True AOT` (plus ASan/UBSan/TSan where relevant).
5. Fix any confirmed defect immediately and lock the test into the repository regression suite.

## Related Documentation

- [Runtime Contract](../../docs/internals/runtime-contract.md)
- [Stability Contract](../../docs/internals/stability-contract.md)
- [Testing and Hardening Plan](../../docs/internals/testing-and-hardening-plan.md)
- [Security Model](../../docs/SECURITY.md)
