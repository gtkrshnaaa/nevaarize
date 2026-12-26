"""Allowlists and forbidden artifacts for the dependency policy."""

CPP_STANDARD_HEADERS = frozenset("""
algorithm any array atomic barrier bit bitset charconv chrono codecvt compare
concepts condition_variable coroutine deque exception execution expected
filesystem flat_map flat_set format forward_list fstream functional future
generator initializer_list iomanip ios iosfwd iostream istream iterator latch
limits list locale map mdspan memory memory_resource mutex new numbers numeric
optional ostream print queue random ranges ratio regex scoped_allocator
semaphore set shared_mutex source_location span spanstream sstream stack
stacktrace stdexcept stdfloat stop_token streambuf string string_view strstream
syncstream system_error thread tuple type_traits typeindex typeinfo unordered_map
unordered_set utility valarray variant vector version contracts debugging
hazard_pointer inplace_vector linalg rcu simd text_encoding
cassert cctype cerrno cfenv cfloat cinttypes climits clocale cmath csetjmp
csignal cstdarg cstddef cstdint cstdio cstdlib cstring ctime cuchar cwchar
cwctype
""".split())

C_STANDARD_HEADERS = frozenset("""
assert.h complex.h ctype.h errno.h fenv.h float.h inttypes.h iso646.h limits.h
locale.h math.h setjmp.h signal.h stdalign.h stdarg.h stdatomic.h stdbool.h
stddef.h stdint.h stdio.h stdlib.h stdnoreturn.h string.h tgmath.h threads.h
time.h uchar.h wchar.h wctype.h
""".split())

COMPILER_INTRINSIC_HEADERS = frozenset({
    "cpuid.h",
    "immintrin.h",
})

OS_INTERFACE_HEADERS = frozenset("""
arpa/inet.h elf.h fcntl.h linux/audit.h linux/filter.h linux/seccomp.h netdb.h netinet/in.h
netinet/tcp.h poll.h pthread.h sched.h sys/epoll.h sys/mman.h sys/mount.h sys/prctl.h
sys/resource.h sys/select.h sys/socket.h sys/stat.h sys/syscall.h sys/time.h sys/types.h
sys/uio.h sys/un.h sys/wait.h ucontext.h unistd.h windows.h
""".split())

ALLOWED_ANGLE_HEADERS = (
    CPP_STANDARD_HEADERS
    | C_STANDARD_HEADERS
    | COMPILER_INTRINSIC_HEADERS
    | OS_INTERFACE_HEADERS
)

ALLOWED_PROJECT_INCLUDE_DIRS = ("core/include", "core/stdlib/include")

SKIP_DIR_NAMES = frozenset({".git", "build", "bin", "dist", "__pycache__"})

FORBIDDEN_MANIFEST_NAMES = frozenset("""
package.json package-lock.json yarn.lock pnpm-lock.yaml bun.lockb
cargo.toml cargo.lock go.mod go.sum composer.json composer.lock
requirements.txt pyproject.toml poetry.lock pipfile pipfile.lock
gemfile gemfile.lock build.zig build.zig.zon vcpkg.json conanfile.txt
conanfile.py cmakelists.txt meson.build build.bazel module.bazel workspace
workspace.bazel setup.py setup.cfg pom.xml build.gradle build.gradle.kts
package.swift mix.exs
""".split())

FORBIDDEN_MANIFEST_SUFFIXES = (".csproj", ".sln", ".vcxproj")

FORBIDDEN_DIR_NAMES = frozenset({
    "node_modules", "vendor", "third_party", "thirdparty", "third-party",
    "deps", "external", "_deps", "subprojects", ".venv", "venv",
})

FORBIDDEN_BINARY_SUFFIXES = (".a", ".so", ".dll", ".dylib", ".lib", ".o", ".obj")

FORBIDDEN_SOURCE_TOKENS = (
    "dlopen", "dlsym", "dlmopen",
    "LoadLibraryA", "LoadLibraryW", "LoadLibrary", "GetProcAddress",
)

FORBIDDEN_BUILD_TOKENS = (
    "pkg-config", "find_package", "fetchcontent", "externalproject",
    "vcpkg", "conan",
)

ALLOWED_BASELINE_ARCH = "x86-64-v2"
ALLOWED_INCLUDE_FLAG_VALUES = frozenset({
    "$(INC_DIR)", "$(STDLIB_INC)", "core/include", "core/stdlib/include",
})

ALLOWED_LINKED_LIBRARY_PATTERN = (
    r"^(?:linux-vdso\.so(?:\.\d+)*|"
    r"ld-linux(?:-[A-Za-z0-9_]+)*(?:\.so(?:\.\d+)*)?|"
    r"lib(?:stdc\+\+|m|gcc_s|c|pthread|rt|dl)\.so(?:\.\d+)*)$"
)
