# Strict Dependency Policy

Nevaarize permits zero external C++ dependencies. The compiler, runtime, and standard library use only the C++26 standard library, compiler-provided intrinsic headers, and the documented Linux/POSIX operating-system interfaces. External libraries, package managers, vendored code, prebuilt archives, and dynamic loading APIs are forbidden.

## Allowed Surfaces

- C++26 standard library headers, including the standard `c*` wrapper headers.
- Standard C compatibility headers shipped with the C++ toolchain.
- Compiler intrinsic headers required for CPU detection and SIMD: `cpuid.h` and `immintrin.h`.
- Operating-system interface headers explicitly allowlisted in `scripts/dependency_policy/rules.py`: POSIX/Linux socket, process, memory, file, signal, poll, epoll, pthread, mount, seccomp-BPF filter, audit-architecture, prctl, ELF symbol-table metadata, and `ucontext.h` hardware-trap/profiler interfaces, plus guarded Windows platform headers for source portability.
- Local project headers resolved inside `core/include`, `core/stdlib/include`, or the including file's directory. Project include directories may not contain files that shadow allowlisted system header names such as `vector` or `sys/socket.h`.
- Runtime libraries supplied by the platform toolchain: Linux vDSO, dynamic loader, `libstdc++`, `libm`, `libgcc_s`, `libc`, and optional glibc POSIX components `libpthread`, `librt`, and `libdl` when present. Release binaries statically link the same allowlisted system C/C++ runtime libraries to minimize process RSS; static binaries with no dynamic dependencies pass the linkage audit.

## Forbidden by Policy

- Any angle-bracket include outside the explicit allowlist.
- Quoted includes containing absolute paths, parent traversal, or targets that do not resolve inside the repository.
- Computed includes, `#include_next`, `#import`, and `#pragma comment(lib, ...)`.
- `dlopen`, `dlsym`, `dlmopen`, `LoadLibrary`, and `GetProcAddress` dynamic loading APIs.
- Package manifests, lockfiles, CMake/Meson/Bazel build definitions, vendored dependency directories, and prebuilt libraries or object files.
- Explicit `-l...` linker flags, `-Wl,`/`-Xlinker` injection, external include flags (`-isystem`, `-idirafter`, `-iquote`, `-include`, `-imacros`, `--sysroot`, `-nostdinc*`), and absolute or parent `-I` paths.
- Non-baseline architecture targeting such as `-march=native`, `-mtune=native`, or any `-march` value other than `x86-64-v2` / `$(BASELINE_ARCH)`.
- Dependency acquisition tooling in build scripts: `pkg-config`, `find_package`, `FetchContent`, `ExternalProject`, `vcpkg`, and `conan`.

The Docker test image installs host tooling such as compilers, Python 3, Node.js, Go, Rust, and Valgrind only to run the repository's test and policy scripts. None of those toolchains or packages are linked into the Nevaarize binary or exposed as language dependencies. Python 3 is required to run the policy guard itself; it is build tooling, not a runtime dependency. User module sharing stays on relative local file imports and the bundled standard library; external package acquisition remains outside the zero-dependency core boundary.

## Enforcement

The policy is executable, not advisory:

- `Makefile` evaluates `scripts/check_dependencies.py --source-only` during parsing, before any compilation. A violation stops every make target immediately.
- `Makefile` rejects forbidden command-line overrides in `CXXFLAGS*` and `INCLUDES` before compiling.
- `Makefile` defaults to `clang++` in `-std=c++26` mode, rejects older or non-standard `-std=` flags, and fails early when the selected compiler does not support C++26. Clang 18+ or GCC 14+ is required for the build toolchain.
- The release link writes to a temporary output, runs the binary linkage audit, and only then renames it to `bin/nevaarize`. Failed audits delete the temporary binary. Statically linked binaries are accepted only when `ldd` reports no dynamic dependencies; any foreign library dependency remains a hard failure.
- `scripts/test.sh deps-check`, `build`, `clean-build`, `all`, `adequacy`, and `verify` run the source guard, the behavioral guard self-tests, and the binary linkage audit.
- `tests/policy/test_dependency_guard.py` verifies that each forbidden include, manifest, directory, prebuilt artifact, compiler flag, dynamic loading API, and extra linked library is rejected by the real guard.
- `tests/adequacy/run_adequacy.py` includes source policy, guard self-tests, and binary linkage as regression gates.

Any future need for a new POSIX header or platform runtime library requires an explicit allowlist update in `scripts/dependency_policy/rules.py` together with this document. Extending the allowlist is a deliberate policy change, never an implicit dependency addition.

## Commands

```bash
python3 scripts/check_dependencies.py --source-only
python3 scripts/check_dependencies.py --binary bin/nevaarize --binary-only
python3 tests/policy/test_dependency_guard.py
make policy-check
./scripts/test.sh deps-check
```
