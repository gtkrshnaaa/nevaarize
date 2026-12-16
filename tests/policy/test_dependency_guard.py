#!/usr/bin/env python3
"""Behavioral tests for the strict dependency policy guard."""

from __future__ import annotations

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GUARD = ROOT / "scripts" / "check_dependencies.py"
sys.path.insert(0, str(ROOT / "scripts"))

from dependency_policy.binary_audit import audit_ldd_output

VALID_MAKEFILE = """\
BASELINE_ARCH ?= x86-64-v2
CXXFLAGS := -std=c++26 -march=$(BASELINE_ARCH) -mtune=generic -fstack-protector-strong -D_FORTIFY_SOURCE=2
INCLUDES := -Icore/include -Icore/stdlib/include
SOURCE_GUARD := python3 scripts/check_dependencies.py --source-only
BINARY_GUARD := python3 scripts/check_dependencies.py --binary $@ --binary-only
"""


class DependencyGuardTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)
        self.write("Makefile", VALID_MAKEFILE)
        self.write("core/include/ok.hpp", "#include <vector>\n#include <sys/socket.h>\n")
        self.write("core/src/main.cpp", '#include "ok.hpp"\n#include <string>\nint main() { return 0; }\n')

    def tearDown(self):
        self._tmp.cleanup()

    def write(self, rel: str, text: str):
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def append(self, rel: str, text: str):
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("a", encoding="utf-8") as handle:
            handle.write(text)

    def run_guard(self, *extra: str, root: Path | None = None):
        target = root or self.root
        return subprocess.run(
            [sys.executable, str(GUARD), "--root", str(target), "--source-only", *extra],
            capture_output=True,
            text=True,
            timeout=30,
        )

    def assert_rejected(self, needle: str):
        result = self.run_guard()
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(needle, result.stderr)

    def test_valid_fixture_passes(self):
        result = self.run_guard()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("source, headers, manifests and build flags are strict", result.stdout)

    def test_rejects_third_party_angle_include(self):
        self.append("core/src/main.cpp", "#include <openssl/ssl.h>\n")
        self.assert_rejected("external include not allowed: <openssl/ssl.h>")

    def test_rejects_computed_include(self):
        self.append("core/src/main.cpp", "#include THIRD_PARTY_HEADER\n")
        self.assert_rejected("computed includes are forbidden")

    def test_rejects_include_next(self):
        self.append("core/src/main.cpp", "#include_next <vector>\n")
        self.assert_rejected("forbidden preprocessor directive #include_next")

    def test_rejects_absolute_quoted_include(self):
        self.append("core/src/main.cpp", '#include "/usr/include/curl/curl.h"\n')
        self.assert_rejected("quoted include must resolve inside repo")

    def test_rejects_missing_local_include(self):
        self.append("core/src/main.cpp", '#include "vendor/secret.hpp"\n')
        self.assert_rejected("quoted include must resolve inside repo")

    def test_rejects_traversal_include(self):
        self.append("core/src/main.cpp", '#include "../outside.hpp"\n')
        self.assert_rejected("quoted include must resolve inside repo")

    def test_rejects_pragma_comment_lib(self):
        self.append("core/src/main.cpp", '#pragma comment(lib, "curl.lib")\n')
        self.assert_rejected("forbidden pragma comment library directive")

    def test_rejects_dynamic_loading_api(self):
        self.append("core/src/main.cpp", 'void load() { dlopen("libcurl.so", 0); }\n')
        self.assert_rejected("forbidden dynamic loading API: dlopen")

    def test_rejects_forbidden_manifest(self):
        self.write("package.json", "{}\n")
        self.assert_rejected("forbidden dependency manifest: package.json")

    def test_rejects_vendored_directory(self):
        self.write("third_party/lib.hpp", "#include <vector>\n")
        self.assert_rejected("forbidden dependency directory: third_party")

    def test_rejects_prebuilt_archive(self):
        self.write("core/libvendor.a", "binary\n")
        self.assert_rejected("forbidden prebuilt binary artifact: core/libvendor.a")

    def test_rejects_system_header_shadowing(self):
        self.write("core/include/vector", "// shadow\n")
        self.assert_rejected("project header shadows allowlisted system header: core/include/vector")

    def test_rejects_march_native(self):
        makefile = VALID_MAKEFILE.replace("-march=$(BASELINE_ARCH)", "-march=native")
        self.write("Makefile", makefile)
        self.assert_rejected("forbidden -march value: native")

    def test_rejects_unpinned_baseline_arch(self):
        makefile = VALID_MAKEFILE.replace("x86-64-v2", "x86-64-v3", 1)
        self.write("Makefile", makefile)
        self.assert_rejected("BASELINE_ARCH must be pinned to x86-64-v2")

    def test_rejects_outdated_cpp_standard_flag(self):
        makefile = VALID_MAKEFILE.replace("-std=c++26", "-std=c++23")
        self.write("Makefile", makefile)
        self.assert_rejected("C++ standard flag must be -std=c++26 (found -std=c++23)")

    def test_rejects_missing_makefile_source_guard(self):
        makefile = VALID_MAKEFILE.replace("SOURCE_GUARD := python3 scripts/check_dependencies.py --source-only\n", "")
        self.write("Makefile", makefile)
        self.assert_rejected("missing parse-time dependency source guard")

    def test_rejects_explicit_library_link_flag(self):
        self.append("Makefile", "LDFLAGS := -lcurl\n")
        self.assert_rejected("explicit library link flag is forbidden: -lcurl")

    def test_rejects_external_include_flag(self):
        self.append("Makefile", "EXTRA := -I/usr/include/curl\n")
        self.assert_rejected("external include path is forbidden: -I/usr/include/curl")

    def test_rejects_isystem_flag(self):
        self.append("Makefile", "CXXFLAGS += -isystem /usr/include\n")
        self.assert_rejected("forbidden external compiler/include flag")

    def test_rejects_pkg_config_acquisition(self):
        self.append("Makefile", "DEPS := $(shell pkg-config --cflags libcurl)\n")
        self.assert_rejected("forbidden dependency/build token: pkg-config")

    def test_binary_link_allowlist_rejects_extra_library(self):
        allowed = (
            "linux-vdso.so.1 (0x00007fff00000000)\n"
            "libstdc++.so.6 => /lib/x86_64-linux-gnu/libstdc++.so.6 (0x00007fff00000000)\n"
            "libm.so.6 => /lib/x86_64-linux-gnu/libm.so.6 (0x00007fff00000000)\n"
            "libgcc_s.so.1 => /lib/x86_64-linux-gnu/libgcc_s.so.1 (0x00007fff00000000)\n"
            "libc.so.6 => /lib/x86_64-linux-gnu/libc.so.6 (0x00007fff00000000)\n"
            "/lib64/ld-linux-x86-64.so.2 (0x00007fff00000000)\n"
        )
        self.assertEqual(audit_ldd_output(allowed), [])
        forbidden = allowed + "libcurl.so.4 => /lib/x86_64-linux-gnu/libcurl.so.4 (0x00007fff00000000)\n"
        errors = audit_ldd_output(forbidden)
        self.assertTrue(any("libcurl.so.4" in error for error in errors), errors)
        missing = "libssl.so.3 => not found\n"
        self.assertTrue(any("missing dynamic library dependency: libssl.so.3" in error
                            for error in audit_ldd_output(missing)))

    def test_real_repository_source_policy_passes(self):
        result = self.run_guard(root=ROOT)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("source, headers, manifests and build flags are strict", result.stdout)


if __name__ == "__main__":
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(DependencyGuardTests)
    outcome = unittest.TextTestRunner(verbosity=1).run(suite)
    if outcome.wasSuccessful():
        print("[PASS] dependencyGuard")
    raise SystemExit(0 if outcome.wasSuccessful() else 1)
