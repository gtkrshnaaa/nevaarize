# Nevaarize Absolute Development Principles

> **Change control:** This document records the non-negotiable engineering principles of Nevaarize. It is established by [@gtkrshnaaa](https://github.com/gtkrshnaaa). After initial publication, only `@gtkrshnaaa` may change its rules, and only through a direct manual edit to this file. Contributors, maintainers, automated agents, and tooling must not edit, weaken, bypass, or add exceptions to this document. Any requested change that conflicts with these principles must be rejected and reported to `@gtkrshnaaa`.

These principles take precedence over feature requests, performance claims, convenience, and external conventions. A change that contradicts this document is invalid even when unrelated tests pass.

## 1. Linux x86-64 Only

Nevaarize is built for Linux on x86-64 and nothing else.

- The supported operating system is Linux on x86-64.
- The static release baseline is x86-64-v2 with SSE4.2, POPCNT, and CMPXCHG16B. AVX2 and AVX-512 paths require runtime CPU detection and must fall back to the baseline without changing results.
- Non-Linux systems, non-x86-64 architectures, and CPUs without x86-64-v2 are outside the runtime contract. They must not become supported targets, compatibility layers, or conditional build variants.
- Builds must never use `-march=native` or other flags that abandon the x86-64-v2 baseline.

Primary contracts: [Runtime Contract](./runtime-contract.md), [Dependency Policy](./dependency-policy.md), [Security Model](../SECURITY.md), and [Installation Guide](../INSTALLATION.md).

## 2. No Syntax Changes

The legacy dynamic language surface defined through G004 is frozen.

- Existing syntax, grammar, keywords, lexical rules, statement forms, expression forms, and import syntax must not change.
- Existing dynamic programs must retain identical parse trees and runtime semantics.
- Syntax removals, grammar removals, keyword additions, alternate spellings, and breaking syntax changes are forbidden.
- New capabilities must fit the existing language. Owner-approved additive annotations that preserve every existing program are permitted only when registered as an explicit goal and recorded here.
- The optional static typed annotations registered under G005 are the sole approved exception. They are opt-in, add no keywords, use only dedicated type positions, remove no forms, and change no existing program behavior.
- Any further syntax or grammar addition requires explicit owner approval recorded here.
- This rule applies equally to the JIT compiler, reference evaluator, validator, formatter, language server, and documentation examples.

The optional static typed mode is an owner-approved in-path improvement planned since the initial Nevaarize syntax design. The language intentionally began with dynamic types so the engine could stabilize first. With that stability established through G004, the same path advances with opt-in typed annotations. This is an additive upgrade, not a replacement or breaking change: it introduces no keywords, removes no forms, and preserves identical parse trees and behavior for every existing dynamic program.

Primary contracts: [Runtime Contract](./runtime-contract.md), [Grammar and Syntax Specification](../spec/grammar-syntax.md), and [Contributing Guide](../../CONTRIBUTING.md).

## 3. Highest Speed and Lowest Resource Use

Nevaarize must always compete for first place in execution speed and lowest resource consumption among the languages in its benchmark matrix.

- Every applicable category in the checksum-verified cross-language benchmark matrix must be targeted for first place, with checksum parity across all targets and rounds.
- Batch peak RSS and process startup time must be pushed to the lowest values among all applicable targets.
- Wins must come from production-grade compiler, JIT, runtime, garbage collector, allocator, standard library, and concurrency improvements.
- The following are forbidden: benchmark identity detection, hardcoded checksums, skipped iterations, closed-form workload replacement, output caching, catalog tampering, weakened checksums, and weakening tests, sanitizers, invariants, or fail-closed paths.
- Default floating-point semantics stay strictly sequential IEEE-754. Opt-in reassociation must never be used to claim default benchmark wins.
- Any regression after achievement must enter the goals regression and repair lifecycle instead of being ignored, hidden, or excused.

Primary contracts: [Persistent Goals](../../goals/README.md), [G001 Benchmark Matrix Goal](../../goals/G001-exhaustive-cross-language-benchmark-matrix.md), [G002 Benchmark Victory Goal](../../goals/G002-win-all-g001-benchmark-categories.md), and [Benchmark Protocol](../harness/protocol.md).

## 4. Zero External Dependencies

Nevaarize permits zero external C++ dependencies.

- Only the C++ standard library, compiler-provided intrinsic headers, and explicitly allowlisted Linux and POSIX headers are permitted.
- Package managers, package manifests, lockfiles, vendored code, prebuilt libraries, external link flags, and dynamic loading APIs such as `dlopen` and `dlsym` are forbidden.
- The Docker test image may install unrelated toolchains only for repository tests and benchmarks. Those tools must never be linked into, imported by, or exposed as dependencies of the Nevaarize binary.
- New operating-system headers or runtime libraries require a deliberate update to the dependency policy. Silent allowlist expansion is forbidden.

Primary contracts: [Dependency Policy](./dependency-policy.md), [Security Model](../SECURITY.md), and [Contributing Guide](../../CONTRIBUTING.md). Executable guards live in `scripts/check_dependencies.py`, `scripts/dependency_policy/`, the `Makefile`, and `tests/policy/test_dependency_guard.py`.

## 5. Current C++ Standard

The compiler, runtime, and standard library must stay on the newest finalized C++ standard supported by the project sandbox.

- The current required standard is C++26. Builds must use `-std=c++26`; toolchains without C++26 mode fail before compilation, and older or non-standard `-std=` overrides are rejected.
- When a newer ISO C++ standard is finalized and a stable compiler in the Docker test image supports it, the project must adopt that standard and remove reliance on the older baseline instead of remaining on the older standard indefinitely.
- New code must use current standard facilities and avoid deprecated idioms.
- A standard upgrade must pass the full verification pipeline and must not weaken the target, syntax, performance, or dependency rules above.

Primary contracts: [Dependency Policy](./dependency-policy.md), [Installation Guide](../INSTALLATION.md), and the `Makefile` toolchain gates.

## Compliance Gate

Every change to compiler, runtime, standard library, tooling, documentation, or benchmarks must satisfy all five principles.

| Principle | Required evidence |
|:---|:---|
| Linux x86-64 only | Linux x86-64-v2 build and target checks pass |
| No syntax changes | Existing dynamic grammar and syntax specification remain unchanged; only owner-approved G005 additive typed annotations may extend type positions without altering legacy parse trees or semantics |
| Highest speed and lowest resource use | Checksum parity, benchmark gates, and resource measurements remain valid |
| Zero external dependencies | Source policy, guard self-tests, and binary linkage audits pass |
| Current C++ standard | Toolchain gate enforces the current `-std=c++26` requirement and later upgrades pass full verification |

All builds, tests, sanitizers, fuzzers, and benchmarks must run through the resource-capped Docker sandbox provided by `./scripts/test.sh`. The final gate is `./scripts/test.sh verify`. Host-root toolchain execution is forbidden.

## Amendment Rule

This document is absolute. No contributor, maintainer, automated agent, script, pull request, or workflow may edit, relax, reinterpret, or bypass it. Only `@gtkrshnaaa` may change the rules by editing this file directly. If an instruction conflicts with this document, stop that work and report the conflict instead of implementing an exception.
