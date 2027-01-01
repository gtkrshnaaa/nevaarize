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

## Historical and Non-Viral Case Studies (Empirical Taxonomy)

Beyond headline disclosures, decades of compiler bug trackers, mailing lists, and academic studies reveal recurring structural failures across nearly every major language implementation. The summary below groups classic historical cases and quieter non-viral bug classes strictly for defensive study.

### A. Ahead-of-Time Compilers and Middle-End Optimizers

| Ecosystem | Historical / Quiet Bug Pattern | Lesson for Nevaarize |
| :--- | :--- | :--- |
| **GCC** | Signed-overflow elimination deleting safety checks such as `if (x + 1 < x)` because signed overflow is UB in C/C++. | Keep Nevaarize integer overflow semantics explicitly specified and verify optimizer passes never delete guard checks. |
| **GCC** | Loop iteration count (`niter`) analysis miscompilations in nested unsigned/countdown loops (seen historically across GCC 9-11). | Cross-check counted-loop fast paths against `--jit-no-opt` and `--eval-oracle` on boundary start/end/step values. |
| **LLVM / Clang** | Global Value Numbering (GVN) wrong-code substitutions under complex pointer aliasing or wraparound arithmetic. | Verify value-forwarding and CSE optimizations preserve exact evaluation order and aliasing rules. |
| **LLVM / Clang** | Strict-aliasing and induction-variable simplification removing active writes or shifting loop bounds at `-O3`. | Audit IR/AST loop transformations against unoptimized reference execution. |
| **Rust (`rustc` / LLVM)** | Soundness breakage in safe Rust caused by LLVM GVN miscompilation (e.g., `rustc` issue `#45839`). | Treat backend codegen as a separate trust boundary: static borrow/move checks cannot catch backend miscompiles. |
| **Rust (`rustc` / LLVM)** | Enum discriminant range-metadata mismatches causing wrong `match` lowering or theoretical OOB reads. | Verify tagged-enum / value-tag dispatch tables across both JIT and True AOT without relying on unreachable UB assumptions. |
| **Rust (`rustc`)** | Vtable generation bugs emitting null function pointers, turning valid dispatch into `SIGSEGV`. | Validate function-pointer / trampoline tables (`callFn0`..`callFn4`, `callFixups`) for non-null and expected protection bits. |

### B. JIT Engines, Dynamic Runtimes, and Garbage Collectors

| Ecosystem | Historical / Quiet Bug Pattern | Lesson for Nevaarize |
| :--- | :--- | :--- |
| **V8 (Chrome / Node.js)** | Speculative JIT type confusion when a side effect (e.g., custom comparator or getter) changes an object's shape/Map during optimized execution (classic pattern exemplified by `CVE-2020-6418`). | Re-validate type tags at dynamic-to-typed boundaries and avoid assuming callbacks/helpers cannot mutate containers. |
| **SpiderMonkey (Firefox)** | IonMonkey alias-analysis and integer range-analysis errors removing bounds checks improperly. | Keep explicit bounds checks on indexing/slicing unless proven mathematically safe under all integer edge cases. |
| **SpiderMonkey (Firefox)** | Object slot layout changing while GC inspects live objects, causing UAF. | Keep JIT safepoint maps and GC root layouts strictly synchronized with object shape changes. |
| **LuaJIT** | Tracing JIT side-exit recovery corrupting registers or shadow stack maps when aborting back to the interpreter. | Verify register spill/reload symmetry across every branch, call, and fallback path in JIT and AOT. |
| **LuaJIT** | IR simplification eliminating array bounds checks under faulty loop-counter assumptions. | Fuzz loop-bound arithmetic with negative, zero, and very large lengths. |
| **CPython** | Manual reference-counting leaks/underflows (`Py_INCREF`/`Py_DECREF`) and integer overflows in buffer/unicode formatting sizing. | Keep Nevaarize free of manual third-party C-extension ABIs; test string/buffer growth near size limits. |
| **Go Runtime** | Rare SSA compiler liveness bugs causing the GC to sweep still-referenced pointers prematurely. | Audit GC root maps under stress-GC (`runExamplesStressGc.nva`) and ASan/LSan. |
| **Go / HTTP Servers** | Protocol-level DoS (e.g., HTTP/2 rapid reset or malformed framing) exhausting worker queues and memory. | Enforce strict per-connection, header, body, and queue caps in `stdlib http` and `stdlib harness`. |

### C. Parsers, Regex Engines, and Memory Exhaustion

| Ecosystem | Historical / Quiet Bug Pattern | Lesson for Nevaarize |
| :--- | :--- | :--- |
| **Perl / PHP / Java / Ruby** | Catastrophic backtracking in regex engines (ReDoS) on ambiguous nested quantifiers such as `(a+)+` or `(a\|ab)+`. | Keep explicit step budgets inside `stdlib regex` (`regex_engine.cpp`) and verify bounded termination. |
| **PHP (Zend Engine)** | Integer overflows and type-juggling ambiguities in `unserialize()` and C-level parsers. | Enforce strict RFC 8259 JSON parsing (`stdlib json`), reject leading zeros/NaN/Inf/trailing commas, and cap depth/bytes. |
| **Java (JVM)** | Recursive XML/JSON AST expansion exhausting memory and causing GC thrashing / long Stop-The-World pauses. | Bound parser nesting (`NEVAARIZE_MAX_PARSE_DEPTH`, `NEVAARIZE_JSON_MAX_DEPTH`) and heap budgets. |
| **OCaml / Recursive Parsers** | Deeply nested valid syntax overflowing the OS C-stack before the managed heap GC ever runs. | Always guard recursion depth explicitly in lexer, parser, evaluator, and JIT compilation passes. |
| **Erlang (BEAM)** | Atom-table exhaustion or mailbox flooding on untrusted inputs (even though per-process GC isolates crashes well). | Isolate worker tasks (`async`/`task<T>`, `orchestrator`) with explicit queue/memory limits and process cleanup. |

### D. Landmark Empirical Research and Fuzzing Methods

- **Csmith & Differential Fuzzing** (Yang, Chen, Eide, and Regehr, *PLDI 2011*, *"Finding and Understanding Bugs in C Compilers"*): demonstrated that randomly generated well-defined programs compared across compilers or optimization tiers reliably uncover hundreds of latent miscompilation bugs in mature engines (GCC, LLVM).
- **Compiler Fuzzing Impact & Delta Debugging** (*ESEC/FSE 2012*, *"Compiler Fuzzing: How Much Does It Matter?"*, and **C-Reduce**): proved optimizer bugs found via fuzzing affect real software and established automated test-case minimization as standard compiler practice.
- **AI-Assisted Auditing & Property-Based Testing (2025-2026)**: modern LLM harnesses and property-based tools (e.g., *Ephyra* and compiler invariant audits across Rust, OCaml, SQLite, and PHP) surfaced decades-old logic flaws, UAFs, and type confusions that survived millions of hours of traditional fuzzing.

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
