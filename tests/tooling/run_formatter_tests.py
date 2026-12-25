#!/usr/bin/env python3
"""Verify deterministic idempotent formatter CLI and parse equivalence."""

from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MESSY = """\
function add(a,b) {
x = a + b
if (x > 0) {
print("brace } inside string")
// comment braces { }
return x
}
else {
return 0
}
}
"""
EXPECTED = """\
function add(a,b) {
    x = a + b
    if (x > 0) {
        print("brace } inside string")
        // comment braces { }
        return x
    }
    else {
        return 0
    }
}
"""

passed = 0
total = 0


def check(condition: bool, name: str, detail: str = "") -> None:
    global passed, total
    total += 1
    if condition:
        passed += 1
        print(f"[PASS] {name}")
    else:
        suffix = f": {detail}" if detail else ""
        print(f"[FAIL] {name}{suffix}")


def run(binary: Path, *args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run([str(binary), *args], cwd=ROOT, capture_output=True, text=True, timeout=20)


def main() -> int:
    parser = argparse.ArgumentParser(description="Run Nevaarize formatter tests.")
    parser.add_argument("--bin", default="./bin/nevaarize")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1

    with tempfile.TemporaryDirectory(dir="/tmp") as tmp:
        target = Path(tmp) / "messy.nva"
        original = MESSY
        target.write_text(original, encoding="utf-8")

        before = run(binary, "-grammar", str(target))
        check(before.returncode == 0, "messy fixture starts grammatically valid", before.stderr[-300:])

        check_result = run(binary, "fmt", "--check", str(target))
        check(check_result.returncode == 1 and "would reformat:" in check_result.stdout
              and target.read_text(encoding="utf-8") == original,
              "fmt --check reports drift without writing", check_result.stdout + check_result.stderr)

        formatted = run(binary, "fmt", str(target))
        content = target.read_text(encoding="utf-8")
        check(formatted.returncode == 0 and content == EXPECTED,
              "fmt canonicalizes indentation, spacing, and blank lines",
              f"rc={formatted.returncode} content={content!r}")

        clean_check = run(binary, "fmt", "--check", str(target))
        check(clean_check.returncode == 0, "fmt --check passes after formatting", clean_check.stdout)

        second = run(binary, "fmt", str(target))
        check(second.returncode == 0 and target.read_text(encoding="utf-8") == content,
              "fmt is idempotent on formatted output")

        after = run(binary, "-grammar", str(target))
        check(after.returncode == 0, "formatted output remains grammatically valid", after.stderr[-300:])

        invalid = Path(tmp) / "invalid.nva"
        invalid_text = "function broken( {\n  x = 1\n"
        invalid.write_text(invalid_text, encoding="utf-8")
        invalid_result = run(binary, "fmt", str(invalid))
        check(invalid_result.returncode != 0 and invalid.read_text(encoding="utf-8") == invalid_text,
              "fmt fails closed on invalid syntax", invalid_result.stderr[-300:])

        help_result = run(binary, "fmt", "--help")
        help_main = run(binary, "--help")
        check(help_result.returncode == 0 and "fmt [--check]" in help_result.stdout
              and "fmt" in help_main.stdout,
              "CLI advertises formatter command and help", help_result.stdout + help_main.stdout)

    print("=" * 80)
    print(f"Summary: {passed}/{total} formatter checks passed")
    if passed == total:
        print(f"[PASS] formatter suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] formatter suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
