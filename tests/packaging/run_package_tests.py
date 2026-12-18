#!/usr/bin/env python3
"""Verify deterministic Nevaarize release packaging and extracted artifacts."""

from __future__ import annotations

import hashlib
import json
import os
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PACKAGE_SH = ROOT / "scripts" / "package.sh"
PACKAGE_PY = ROOT / "scripts" / "package_release.py"
BINARY = ROOT / "bin" / "nevaarize"
REQUIRED_FILES = {
    "LICENSE",
    "README.md",
    "bin/nevaarize",
    "docs/INSTALLATION.md",
    "docs/stdlib/README.md",
    "docs/stdlib/json.md",
}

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


def run(args: list[str], env: dict[str, str] | None = None,
        timeout: int = 120) -> subprocess.CompletedProcess[str]:
    return subprocess.run(args, cwd=ROOT, env=env, capture_output=True,
                          text=True, timeout=timeout)


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def expected_version(binary: Path) -> str:
    proc = run([str(binary), "--version"])
    if proc.returncode != 0 or not proc.stdout.strip():
        raise RuntimeError(f"cannot determine version: {proc.stderr.strip()}")
    return proc.stdout.splitlines()[0].split()[1]


def package_run(output: Path, extra: list[str], env: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    return run(["bash", str(PACKAGE_SH), "--output", str(output), *extra], env=env)


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="nevaarize-package-test-") as temp_dir:
        work = Path(temp_dir)
        version = expected_version(BINARY) if BINARY.is_file() else "v0.2.3"

        syntax_bash = run(["bash", "-n", str(PACKAGE_SH)])
        syntax_python = run([
            sys.executable, "-c",
            "import pathlib,sys; compile(pathlib.Path(sys.argv[1]).read_text(encoding='utf-8'), sys.argv[1], 'exec')",
            str(PACKAGE_PY),
        ])
        check(
            syntax_bash.returncode == 0 and syntax_python.returncode == 0,
            "package shell and Python helper syntax checks pass",
            f"bash={syntax_bash.stderr.strip()} python={syntax_python.stderr.strip()}",
        )

        help_run = run(["bash", str(PACKAGE_SH), "--help"])
        help_markers = ("--output", "--version", "--skip-build", "linux-x86_64",
                        "manifest.json", "sha256", "BUILD_JOBS")
        check(
            help_run.returncode == 0 and all(marker in help_run.stdout for marker in help_markers),
            "package --help documents options, target, and artifacts",
            help_run.stderr[:400],
        )

        error_backup = work / "not-a-directory"
        error_backup.write_text("file", encoding="utf-8")
        error_cases = [
            (["--unknown"], "Unknown option"),
            (["--skip-build", "--version", "bad version", "--output", str(work / "bad-version")],
             "Invalid version"),
            (["--skip-build", "--output", str(error_backup)], "Cannot create output directory"),
        ]
        error_failures: list[str] = []
        for extra, marker in error_cases:
            proc = run(["bash", str(PACKAGE_SH), *extra])
            if proc.returncode == 0 or marker not in proc.stderr:
                error_failures.append(f"{extra}: rc={proc.returncode} stderr={proc.stderr[:160]!r}")
        check(
            not error_failures,
            "package CLI and version validation fail closed",
            "; ".join(error_failures[:2]),
        )

        dist1 = work / "dist1"
        build_run = package_run(dist1, [])
        package_name = f"nevaarize-{version}-linux-x86_64"
        archive1 = dist1 / f"{package_name}.tar.gz"
        checksum1 = dist1 / f"{package_name}.tar.gz.sha256"
        manifest_path1 = dist1 / f"{package_name}.manifest.json"
        artifacts_ok = build_run.returncode == 0 and all(
            path.is_file() for path in (archive1, checksum1, manifest_path1)
        )
        manifest1: dict = {}
        if artifacts_ok:
            try:
                manifest1 = json.loads(manifest_path1.read_text(encoding="utf-8"))
            except Exception:
                manifest1 = {}
        metadata_ok = (
            artifacts_ok
            and manifest1.get("name") == "nevaarize"
            and manifest1.get("version") == version
            and manifest1.get("target") == "linux-x86_64"
            and manifest1.get("baseline") == "x86-64-v2"
            and manifest1.get("binary", {}).get("path") == "bin/nevaarize"
            and manifest1.get("binary", {}).get("sha256") == sha256_file(BINARY)
            and manifest1.get("binary", {}).get("size") == BINARY.stat().st_size
            and manifest1.get("files") == sorted(manifest1.get("files", []))
            and REQUIRED_FILES.issubset(set(manifest1.get("files", [])))
        )
        check(
            metadata_ok,
            "package default build produces archive, checksum, and valid manifest metadata",
            f"rc={build_run.returncode} out={build_run.stdout[-200:]!r} err={build_run.stderr[-300:]!r}",
        )

        archive_ok = artifacts_ok
        archive_detail = ""
        if archive_ok:
            archive_digest = sha256_file(archive1)
            checksum_expected = f"{archive_digest}  {archive1.name}\n"
            if checksum1.read_text(encoding="utf-8") != checksum_expected:
                archive_ok = False
                archive_detail = "checksum file does not match archive digest"
            with tarfile.open(archive1, "r:gz") as archive:
                members = archive.getmembers()
                names = [member.name for member in members]
                prefix = f"{package_name}/"
                required_members = {f"{prefix}{relative}" for relative in REQUIRED_FILES}
                required_members.add(f"{prefix}manifest.json")
                if not required_members.issubset(set(names)):
                    archive_ok = False
                    archive_detail = f"missing members={sorted(required_members - set(names))[:4]}"
                if archive_ok:
                    for member in members:
                        if member.name != package_name and not member.name.startswith(prefix):
                            archive_ok = False
                            archive_detail = f"unexpected prefix: {member.name}"
                            break
                        if ".." in Path(member.name).parts or member.name.startswith("/"):
                            archive_ok = False
                            archive_detail = f"unsafe path: {member.name}"
                            break
                        if member.mtime != 0 or member.uid != 0 or member.gid != 0:
                            archive_ok = False
                            archive_detail = f"non-deterministic metadata: {member.name}"
                            break
                        if not (member.isdir() or member.isfile()):
                            archive_ok = False
                            archive_detail = f"unexpected entry type: {member.name}"
                            break
                if archive_ok:
                    bin_member = archive.getmember(f"{prefix}bin/nevaarize")
                    if (bin_member.mode & 0o777) != 0o755:
                        archive_ok = False
                        archive_detail = f"binary mode={oct(bin_member.mode)}"
                    archive_manifest = json.loads(archive.extractfile(f"{prefix}manifest.json").read().decode("utf-8"))
                    if archive_manifest != manifest1:
                        archive_ok = False
                        archive_detail = "internal and external manifests differ"
                    payload = sorted(
                        member.name[len(prefix):]
                        for member in members
                        if member.isfile() and member.name != f"{prefix}manifest.json"
                    )
                    if payload != manifest1.get("files"):
                        archive_ok = False
                        archive_detail = "manifest file list does not match archive payload"
        check(
            archive_ok,
            "archive checksum, prefix, deterministic metadata, modes, and payload manifest match",
            archive_detail,
        )

        extracted_ok = False
        extracted_detail = ""
        if artifacts_ok:
            extract_root = work / "extracted"
            extract_root.mkdir()
            try:
                with tarfile.open(archive1, "r:gz") as archive:
                    archive.extractall(extract_root)
                extracted_binary = extract_root / package_name / "bin" / "nevaarize"
                env = dict(os.environ)
                env.pop("NEVAARIZE_DOCS_DIR", None)
                version_proc = run([str(extracted_binary), "--version"], env=env)
                smoke_script = work / "package-smoke.nva"
                smoke_script.write_text('print("package-ok")\n', encoding="utf-8")
                smoke_proc = run([str(extracted_binary), str(smoke_script)], env=env)
                docs_proc = run([str(extracted_binary), "docs", "module", "json"], env=env)
                extracted_ok = (
                    version_proc.returncode == 0
                    and version_proc.stdout.splitlines()[0].split()[1] == version
                    and smoke_proc.returncode == 0
                    and smoke_proc.stdout == "package-ok\n"
                    and docs_proc.returncode == 0
                    and "PointerGet" in docs_proc.stdout
                )
                if not extracted_ok:
                    extracted_detail = (
                        f"version={version_proc.returncode}/{version_proc.stdout[:80]!r} "
                        f"smoke={smoke_proc.returncode}/{smoke_proc.stdout[:80]!r} "
                        f"docs={docs_proc.returncode}/{docs_proc.stderr[:120]!r}"
                    )
            except Exception as exc:
                extracted_detail = str(exc)
        check(
            extracted_ok,
            "extracted package binary matches version and runs smoke and canonical docs checks",
            extracted_detail,
        )

        dist2 = work / "dist2"
        rebuild_run = package_run(dist2, ["--skip-build"])
        archive2 = dist2 / f"{package_name}.tar.gz"
        manifest_path2 = dist2 / f"{package_name}.manifest.json"
        checksum2 = dist2 / f"{package_name}.tar.gz.sha256"
        determinism_ok = (
            rebuild_run.returncode == 0
            and artifacts_ok
            and archive2.is_file()
            and archive1.read_bytes() == archive2.read_bytes()
            and manifest_path1.read_text(encoding="utf-8") == manifest_path2.read_text(encoding="utf-8")
            and checksum1.read_text(encoding="utf-8") == checksum2.read_text(encoding="utf-8")
        )
        check(
            determinism_ok,
            "rebuilding the same package produces byte-identical archive, checksum, and manifest",
            rebuild_run.stderr[:300],
        )

        override_version = "v9.9.9"
        dist3 = work / "dist3"
        override_run = package_run(dist3, ["--skip-build", "--version", override_version])
        override_name = f"nevaarize-{override_version}-linux-x86_64"
        override_archive = dist3 / f"{override_name}.tar.gz"
        override_manifest = dist3 / f"{override_name}.manifest.json"
        override_ok = override_run.returncode == 0 and override_archive.is_file() and override_manifest.is_file()
        if override_ok:
            override_ok = json.loads(override_manifest.read_text(encoding="utf-8")).get("version") == override_version
        check(
            override_ok,
            "--version override names artifacts and updates manifest version",
            override_run.stderr[:300],
        )

        release_doc = ROOT / "docs" / "RELEASE.md"
        release_text = release_doc.read_text(encoding="utf-8") if release_doc.is_file() else ""
        readme = (ROOT / "README.md").read_text(encoding="utf-8")
        makefile = (ROOT / "Makefile").read_text(encoding="utf-8")
        test_sh = (ROOT / "scripts" / "test.sh").read_text(encoding="utf-8")
        plan = (ROOT / "docs" / "internals" / "testing-and-hardening-plan.md").read_text(encoding="utf-8")
        doc_markers = ("scripts/package.sh", "make package", "--output", "--version",
                       "--skip-build", "SHA256", "manifest.json", "reproducib")
        wiring_ok = (
            all(marker in release_text for marker in doc_markers)
            and "docs/RELEASE.md" in readme
            and "tests/packaging/run_package_tests.py" in test_sh
            and "packaging)" in test_sh
            and "package:" in makefile
            and "run_package_tests.py" in plan
        )
        check(
            wiring_ok,
            "release docs, README, Makefile target, and test runner wiring are present",
            "missing release packaging documentation or wiring",
        )

    print("=" * 80)
    print(f"Summary: {passed}/{total} packaging checks passed")
    if passed == total:
        print(f"[PASS] packaging suite: {passed}/{total} checks passed")
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
