#!/usr/bin/env python3
"""Deterministic verification for the curl-compatible Nevaarize installer."""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import tarfile
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RAW_INSTALL_URL = (
    "https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh"
)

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


def run(
    args: list[str],
    *,
    env: dict[str, str] | None = None,
    timeout: int = 120,
) -> subprocess.CompletedProcess[str]:
    return subprocess.run(args, capture_output=True, text=True, env=env, timeout=timeout)


def create_source_archive(repo_root: Path, archive_path: Path) -> None:
    top = "nevaarize-main"
    skip_top_dirs = {".git", "bin", "build", "dist", "z_listing"}
    skip_suffixes = (".nmod", ".o", ".a", ".so", ".pyc", ".pyo", ".swp", ".swo", "~", ".bak")

    def filter_member(info: tarfile.TarInfo) -> tarfile.TarInfo | None:
        if info.name == top:
            return info
        rel = info.name.split("/", 1)[1] if "/" in info.name else ""
        parts = rel.split("/")
        if not parts or any(part.startswith(".") for part in parts):
            return None
        if parts[0] in skip_top_dirs:
            return None
        if "__pycache__" in parts:
            return None
        if len(parts) >= 3 and parts[0] == "tests" and parts[1] == "fuzz" and parts[2].startswith("corpus_"):
            return None
        if len(parts) >= 2 and parts[0] == "tests" and parts[1] in {"output", "failures"}:
            return None
        if len(parts) >= 3 and parts[:3] == ["tests", "differential", "failures"]:
            return None
        if (
            len(parts) >= 5
            and parts[:4] == ["examples", "stdlibtest", "stdClaw", "data"]
            and parts[-1].endswith((".csv", ".json"))
        ):
            return None
        if parts[-1].endswith(skip_suffixes):
            return None
        return info

    with tarfile.open(archive_path, "w:gz") as archive:
        archive.add(repo_root, arcname=top, filter=filter_member)


def documentation_checks(installer: Path) -> None:
    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    guide_path = ROOT / "docs" / "INSTALLATION.md"
    guide = guide_path.read_text(encoding="utf-8") if guide_path.is_file() else ""
    getting_started = (ROOT / "docs" / "mddocs" / "GETTINGSTARTED.md").read_text(encoding="utf-8")
    install_page = (ROOT / "docs" / "pages" / "installation.html").read_text(encoding="utf-8")
    index_page = (ROOT / "docs" / "index.html").read_text(encoding="utf-8")
    test_sh = (ROOT / "scripts" / "test.sh").read_text(encoding="utf-8")

    check(
        RAW_INSTALL_URL in readme and "curl -fsSL" in readme,
        "README contains corrected curl -fsSL install command",
        "missing quick install command",
    )
    check(
        "docs/INSTALLATION.md" in readme and guide_path.is_file(),
        "README links dedicated installation guide",
    )
    check(
        "curl -ffsSL" not in readme and "curl -ffsSL" not in guide,
        "documentation does not advertise invalid curl -ffsSL command",
    )
    sections = (
        "## Quick Install",
        "## Requirements",
        "## Install Options",
        "## PATH Setup",
        "## Verify the Installation",
        "## Manual Installation",
        "## Update and Uninstall",
        "## Security Notes",
        "## Troubleshooting",
    )
    missing_sections = [section for section in sections if section not in guide]
    guide_ok = (
        not missing_sections
        and RAW_INSTALL_URL in guide
        and "progress bar" in guide.lower()
    )
    check(
        guide_ok,
        "installation guide contains complete tutorial sections, progress bar, and install URL",
        f"missing={missing_sections}",
    )
    related_ok = all(
        RAW_INSTALL_URL in text and "curl -fsSL" in text
        for text in (getting_started, install_page, index_page)
    )
    check(
        related_ok,
        "getting started, installation page, and index include quick install",
    )
    hygiene_files = (
        installer,
        ROOT / "README.md",
        guide_path,
        ROOT / "docs" / "mddocs" / "GETTINGSTARTED.md",
        ROOT / "docs" / "pages" / "installation.html",
        ROOT / "docs" / "index.html",
    )
    hygiene_problems: list[str] = []
    for path in hygiene_files:
        text = path.read_text(encoding="utf-8")
        if chr(0x2014) in text:
            hygiene_problems.append(f"{path.relative_to(ROOT)}: em dash")
        if any(ord(ch) >= 0x1F000 for ch in text):
            hygiene_problems.append(f"{path.relative_to(ROOT)}: emoji")
    check(
        not hygiene_problems,
        "installer and installation documentation are hygiene-clean",
        "; ".join(hygiene_problems),
    )
    check(
        "tests/installer/run_install_tests.py" in test_sh
        and "installer)" in test_sh,
        "scripts/test.sh wires installer verification command",
    )


def cli_and_error_checks(installer: Path, work: Path) -> None:
    syntax = run(["bash", "-n", str(installer)])
    check(syntax.returncode == 0, "installer shell syntax check", syntax.stderr.strip())

    help_result = run(["bash", str(installer), "--help"])
    help_ok = all(
        marker in help_result.stdout
        for marker in (
            RAW_INSTALL_URL,
            "--install-dir",
            "--ref",
            "--source-dir",
            "--compiler",
            "--build-jobs",
            "NEVAARIZE_INSTALL_DIR",
            "C++26",
        )
    )
    check(
        help_result.returncode == 0 and help_ok,
        "installer --help documents usage, options, and environment overrides",
        help_result.stderr[:500],
    )

    unknown = run(["bash", str(installer), "--unknown"])
    check(
        unknown.returncode == 1 and "Unknown option: --unknown" in unknown.stderr,
        "installer rejects unknown options with clear diagnostic",
        unknown.stderr[:500],
    )

    zero_jobs = run(["bash", str(installer), "--build-jobs", "0", "--install-dir", str(work / "zero")])
    check(
        zero_jobs.returncode == 1 and "at least 1" in zero_jobs.stderr,
        "installer rejects zero build jobs",
        zero_jobs.stderr[:500],
    )

    bad_jobs = run(["bash", str(installer), "--build-jobs", "nope", "--install-dir", str(work / "bad")])
    check(
        bad_jobs.returncode == 1 and "positive integer" in bad_jobs.stderr,
        "installer rejects non-numeric build jobs",
        bad_jobs.stderr[:500],
    )

    conflict = run(
        [
            "bash",
            str(installer),
            "--source-dir",
            str(ROOT),
            "--archive-url",
            "file:///tmp/none.tar.gz",
        ]
    )
    check(
        conflict.returncode == 1 and "Use either --archive-url or --source-dir" in conflict.stderr,
        "installer rejects conflicting source options",
        conflict.stderr[:500],
    )

    missing_source = run(
        ["bash", str(installer), "--source-dir", "/definitely/missing", "--install-dir", str(work / "missing")]
    )
    check(
        missing_source.returncode == 1 and "Local source directory not found" in missing_source.stderr,
        "installer rejects missing local source directory",
        missing_source.stderr[:500],
    )

    missing_archive = run(
        [
            "bash",
            str(installer),
            "--archive-url",
            "file:///definitely/missing/nevaarize.tar.gz",
            "--install-dir",
            str(work / "download-fail"),
        ]
    )
    check(
        missing_archive.returncode != 0
        and "Failed to download source archive" in missing_archive.stderr,
        "installer reports source archive download failure",
        missing_archive.stderr[-500:],
    )

    bad_archive = work / "bad.tar.gz"
    bad_archive.write_text("not a tar archive\n", encoding="utf-8")
    extract_fail = run(
        [
            "bash",
            str(installer),
            "--archive-url",
            bad_archive.as_uri(),
            "--install-dir",
            str(work / "extract-fail"),
        ]
    )
    check(
        extract_fail.returncode != 0 and "Failed to extract source archive" in extract_fail.stderr,
        "installer reports malformed source archive",
        extract_fail.stderr[-500:],
    )


def end_to_end_install(installer: Path) -> None:
    with tempfile.TemporaryDirectory(prefix="nevaarize-installer-e2e-") as tmp_str:
        tmp = Path(tmp_str)
        archive = tmp / "source.tar.gz"
        create_source_archive(ROOT, archive)
        check(archive.stat().st_size > 0, "source archive fixture generated")

        home = tmp / "home"
        home.mkdir()
        install_dir = tmp / "install dir" / "bin"
        controlled_tmp = tmp / "tmp"
        controlled_tmp.mkdir()

        env = os.environ.copy()
        for key in (
            "NEVAARIZE_INSTALL_DIR",
            "NEVAARIZE_REF",
            "NEVAARIZE_REPO",
            "NEVAARIZE_ARCHIVE_URL",
            "NEVAARIZE_SOURCE_DIR",
            "NEVAARIZE_CXX",
            "NEVAARIZE_BUILD_JOBS",
        ):
            env.pop(key, None)
        env["HOME"] = str(home)
        env["TMPDIR"] = str(controlled_tmp)

        started = time.monotonic()
        result = run(
            [
                "bash",
                str(installer),
                "--archive-url",
                archive.as_uri(),
                "--install-dir",
                str(install_dir),
                "--build-jobs",
                "2",
            ],
            env=env,
            timeout=900,
        )
        elapsed = time.monotonic() - started
        print(f"[*] End-to-end archive build/install completed in {elapsed:.1f}s")
        detail = (result.stderr[-3000:] + "\n" + result.stdout[-2000:]).strip()
        check(
            result.returncode == 0,
            "installer downloads, extracts, builds, and installs from source archive",
            detail,
        )

        installed = install_dir / "nevaarize"
        check(
            installed.is_file() and os.access(installed, os.X_OK),
            "installed nevaarize binary exists and is executable",
            str(installed),
        )
        check(
            "[OK] Installed Nevaarize v" in result.stdout,
            "installer reports clean successful install summary and version",
            result.stdout[-1000:],
        )
        clean_output = (
            "\r" not in result.stdout
            and "-std=c++26" not in result.stdout
            and "make: Entering" not in result.stdout
            and "Build complete:" not in result.stdout
        )
        check(
            clean_output,
            "installer hides compiler and make output on success with deterministic non-TTY output",
            result.stdout[:1200],
        )
        progress_lines = [
            line
            for line in result.stdout.splitlines()
            if re.match(r"^  \[[#-]{24}\]\s+\d+%  ", line)
        ]
        progress_ok = (
            len(progress_lines) >= 4
            and any("Downloading source archive" in line for line in progress_lines)
            and any("Building release binary" in line for line in progress_lines)
            and any("100%  Installation complete" in line for line in progress_lines)
        )
        check(
            progress_ok,
            "installer renders staged progress bar through completion",
            "\n".join(progress_lines),
        )

        entries = sorted(path.name for path in install_dir.iterdir()) if install_dir.is_dir() else []
        check(
            entries == ["nevaarize"],
            "installer installs only the final binary atomically",
            str(entries),
        )

        leftovers = sorted(path.name for path in controlled_tmp.iterdir())
        check(
            not leftovers,
            "installer removes temporary build directory on exit",
            str(leftovers),
        )

        path_guidance = (
            f"[!] {install_dir} is not in your PATH." in result.stdout
            and f'export PATH="{install_dir}:$PATH"' in result.stdout
        )
        check(
            path_guidance,
            "installer prints PATH guidance for user-local install",
            result.stdout[-1000:],
        )

        home_entries = sorted(path.name for path in home.iterdir())
        check(
            not home_entries,
            "installer does not create or modify shell profile files",
            str(home_entries),
        )

        if installed.is_file() and os.access(installed, os.X_OK):
            version = run([str(installed), "--version"], timeout=30)
            check(
                version.returncode == 0 and version.stdout.startswith("Nevaarize v"),
                "installed binary executes --version",
                version.stderr[:500],
            )
            docs_result = run([str(installed), "docs", "getting-started"], timeout=30)
            check(
                docs_result.returncode == 0
                and RAW_INSTALL_URL in docs_result.stdout
                and "curl -fsSL" in docs_result.stdout,
                "installed binary embeds updated installation documentation",
                docs_result.stderr[:500],
            )
            smoke_script = tmp / "smoke.nva"
            smoke_script.write_text('print("installed-smoke-ok")\n', encoding="utf-8")
            smoke = run([str(installed), str(smoke_script)], timeout=30)
            check(
                smoke.returncode == 0 and smoke.stdout.strip() == "installed-smoke-ok",
                "installed binary executes a smoke program through the JIT",
                smoke.stderr[:500],
            )
        else:
            check(False, "installed binary executes --version", "binary missing")
            check(False, "installed binary embeds updated installation documentation", "binary missing")
            check(False, "installed binary executes a smoke program through the JIT", "binary missing")

        fake_cxx = tmp / "clang++-bad"
        fake_cxx.write_text("#!/bin/sh\nexit 1\n", encoding="utf-8")
        fake_cxx.chmod(0o755)
        fail_install_dir = tmp / "fail-bin"
        fail_tmp = tmp / "fail-tmp"
        fail_tmp.mkdir()
        fail_env = env.copy()
        fail_env["TMPDIR"] = str(fail_tmp)
        failed_build = run(
            [
                "bash",
                str(installer),
                "--archive-url",
                archive.as_uri(),
                "--install-dir",
                str(fail_install_dir),
                "--compiler",
                str(fake_cxx),
            ],
            env=fail_env,
            timeout=120,
        )
        failure_log_ok = (
            failed_build.returncode != 0
            and "Build log (last 20 lines):" in failed_build.stderr
            and "C++26 mode is unavailable" in failed_build.stderr
            and "Release build failed" in failed_build.stderr
            and len(failed_build.stderr.splitlines()) <= 40
        )
        check(
            failure_log_ok,
            "installer reports bounded build log tail and clear failure on compiler error",
            failed_build.stderr[-1200:],
        )
        check(
            not (fail_install_dir / "nevaarize").exists(),
            "failed build does not install a binary",
            str(fail_install_dir),
        )


def main() -> int:
    parser = argparse.ArgumentParser(description="Run Nevaarize installer checks.")
    parser.add_argument(
        "--installer",
        default=str(ROOT / "scripts" / "install.sh"),
        help="Path to scripts/install.sh",
    )
    args = parser.parse_args()
    installer = Path(args.installer).resolve()
    if not installer.is_file():
        print(f"[FAIL] installer not found: {installer}")
        return 1

    documentation_checks(installer)
    with tempfile.TemporaryDirectory(prefix="nevaarize-installer-cli-") as tmp_str:
        cli_and_error_checks(installer, Path(tmp_str))
    end_to_end_install(installer)

    print("=" * 80)
    print(f"Summary: {passed}/{total} installer checks passed")
    if passed == total:
        print(f"[PASS] installer suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] installer suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
