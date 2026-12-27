# No External Extensions Policy

## Policy

Nevaarize does **not** expose a foreign native extension ABI, a dynamic `.so` plugin loader (`dlopen`), or an external C-extension surface. All runtime capabilities ship inside the single statically linked Nevaarize binary built from this repository.

## Rationale

1. **Single Static Binary and Minimal RSS**: Keeping every primitive inside one statically linked, zero-dependency Linux x86-64 binary preserves deterministic deployment, fast cold startup, and minimal resident set size.
2. **ABI and Security Integrity**: Eliminating `dlopen` and external shared-library ABIs removes dynamic loader compatibility issues, symbol-version conflicts, third-party ABI breakage risk, and multi-toolchain sprawl.
3. **Airtight Capability and Sandbox Enforcement**: Every memory mapping, file descriptor, network socket, and subprocess stays under one runtime policy, one GC/safety boundary, and one capability-gating model. Sandboxed workers cannot bypass isolation through foreign native code.

## Recommended Path for Libraries and Drivers

Authors building database drivers, protocol clients, caches, custom allocators, frameworks, or other low-level libraries for Nevaarize should write them directly in **pure `.nva`** using:

- `import stdlib baremetal as bm` for Linux x86-64 virtual memory (`mmap`, `munmap`, `mprotect`, `madvise`, `memfdCreate`), bounds- and alignment-checked typed raw regions (`i32`, `u32`, `u64`, `f32`, `byte`), CPU affinity, monotonic clocks, `rlimit` queries, kernel event loops (`eventfd`, `timerfd`, `signalfd`, `epoll`), and zero-copy I/O (`sendfile`, `splice`).
- Optional static type annotations from G005/G006 for compile-time verification and zero-overhead JIT hot paths.

This approach provides direct access to Linux x86-64 performance primitives while keeping every library portable, auditable, and self-contained inside the single Nevaarize toolchain.

## Relationship to Existing Principles

This policy complements and preserves [Absolute Development Principles](./development-principles.md) and [Dependency Policy](./dependency-policy.md). It does not alter any existing rule in `docs/internals/development-principles.md`.
