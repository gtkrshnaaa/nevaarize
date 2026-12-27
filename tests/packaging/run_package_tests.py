#!/usr/bin/env python3
"""Verify deterministic Nevaarize release packaging and extracted artifacts."""

from __future__ import annotations

import hashlib
import io
import json
import os
import subprocess
import sys
import shutil
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PACKAGE_SH = ROOT / "scripts" / "package.sh"
PACKAGE_PY = ROOT / "scripts" / "package_release.py"
VERIFY_PY = ROOT / "scripts" / "verify_release.py"
BINARY = ROOT / "bin" / "nevaarize"
REQUIRED_FILES = {
    "LICENSE",
    "README.md",
    "bin/nevaarize",
    "docs/INSTALLATION.md",
    "docs/stdlib/README.md",
    "docs/stdlib/json.md",
    "sbom.json",
}
TEST_SEED = "0123456789abcdef" * 4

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
    merged = dict(os.environ)
    merged.setdefault("NEVAARIZE_RELEASE_SEED_HEX", TEST_SEED)
    if env:
        merged.update(env)
    return subprocess.run(args, cwd=ROOT, env=merged, capture_output=True,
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
        version = expected_version(BINARY) if BINARY.is_file() else "v0.3.0"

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
        signature1 = dist1 / f"{package_name}.tar.gz.sig"
        public1 = dist1 / f"{package_name}.pub"
        sbom1 = dist1 / f"{package_name}.sbom.json"
        artifacts_ok = build_run.returncode == 0 and all(
            path.is_file() for path in (archive1, checksum1, manifest_path1, signature1, public1, sbom1)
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
            and manifest1.get("sbom") == "sbom.json"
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

        sig_ok = False
        sig_detail = ""
        if artifacts_ok:
            try:
                sig_value = signature1.read_text(encoding="ascii").strip()
                pub_value = public1.read_text(encoding="ascii").strip()
                sbom_data = json.loads(sbom1.read_text(encoding="utf-8"))
                sig_ok = (len(sig_value) == 128 and all(ch in "0123456789abcdef" for ch in sig_value)
                          and len(pub_value) == 64 and all(ch in "0123456789abcdef" for ch in pub_value)
                          and sbom_data.get("bomFormat") == "Nevaarize-SBOM"
                          and sbom_data.get("metadata", {}).get("version") == version
                          and [c.get("name") for c in sbom_data.get("components", [])]
                          == sorted(set(manifest1.get("files", [])) - {"sbom.json"}))
                if not sig_ok:
                    sig_detail = f"sig={sig_value[:16]} pub={pub_value[:16]} sbom={str(sbom_data)[:200]}"
            except Exception as exc:
                sig_detail = str(exc)
        check(sig_ok, "release emits Ed25519 signature, public key, and deterministic SBOM",
              sig_detail)
        verify_ok = False
        verify_detail = ""
        if artifacts_ok:
            verify_proc = run([sys.executable, str(VERIFY_PY), "--archive", str(archive1),
                               "--binary", str(BINARY)], timeout=60)
            verify_ok = verify_proc.returncode == 0 and "[OK] release verified" in verify_proc.stdout
            verify_detail = verify_proc.stdout[-300:] + verify_proc.stderr[-300:]
        check(verify_ok, "offline release verifier accepts signed deterministic bundle",
              verify_detail)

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
        signature2 = dist2 / f"{package_name}.tar.gz.sig"
        public2 = dist2 / f"{package_name}.pub"
        sbom2 = dist2 / f"{package_name}.sbom.json"
        determinism_ok = (
            rebuild_run.returncode == 0
            and artifacts_ok
            and archive2.is_file()
            and signature2.is_file() and public2.is_file() and sbom2.is_file()
            and archive1.read_bytes() == archive2.read_bytes()
            and manifest_path1.read_text(encoding="utf-8") == manifest_path2.read_text(encoding="utf-8")
            and checksum1.read_text(encoding="utf-8") == checksum2.read_text(encoding="utf-8")
            and signature1.read_text(encoding="utf-8") == signature2.read_text(encoding="utf-8")
            and public1.read_text(encoding="utf-8") == public2.read_text(encoding="utf-8")
            and sbom1.read_text(encoding="utf-8") == sbom2.read_text(encoding="utf-8")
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
        override_ok = (override_run.returncode == 0 and override_archive.is_file()
                       and override_manifest.is_file()
                       and (dist3 / f"{override_name}.tar.gz.sig").is_file()
                       and (dist3 / f"{override_name}.pub").is_file()
                       and (dist3 / f"{override_name}.sbom.json").is_file())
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
                       "--skip-build", "SHA256", "manifest.json", "reproducib",
                       "NEVAARIZE_RELEASE_SEED_HEX", "verify_release.py", "sbom", "Ed25519")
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

        if artifacts_ok and verify_ok:
            def copy_bundle(name: str) -> Path:
                target = work / name
                target.mkdir()
                for item in (archive1, checksum1, signature1, public1, manifest_path1, sbom1):
                    shutil.copy2(item, target / item.name)
                return target

            tamper_dir = copy_bundle("tampered-sig")
            sig_file = tamper_dir / signature1.name
            original_sig = sig_file.read_text(encoding="ascii").strip()
            flipped = ("1" if original_sig[0] == "0" else "0") + original_sig[1:]
            sig_file.write_text(flipped + "\n", encoding="ascii")
            tampered = run([sys.executable, str(VERIFY_PY), "--archive",
                            str(tamper_dir / archive1.name), "--binary", str(BINARY)], timeout=60)
            check(tampered.returncode != 0 and "signature verification failed" in tampered.stderr,
                  "offline verifier rejects a wrong Ed25519 signature",
                  tampered.stdout[-200:] + tampered.stderr[-300:])

            wrong_pub_dir = copy_bundle("wrong-pub")
            other = run([str(BINARY), "release", "public-key"],
                        env={**os.environ, "NEVAARIZE_RELEASE_SEED_HEX": "f" * 64}, timeout=30)
            if other.returncode == 0:
                (wrong_pub_dir / public1.name).write_text(other.stdout, encoding="ascii")
            wrong_pub = run([sys.executable, str(VERIFY_PY), "--archive",
                             str(wrong_pub_dir / archive1.name), "--binary", str(BINARY)], timeout=60)
            check(wrong_pub.returncode != 0, "offline verifier rejects wrong public key / signature",
                  wrong_pub.stderr[-300:])

            missing_dir = copy_bundle("missing-sbom")
            (missing_dir / sbom1.name).unlink()
            missing = run([sys.executable, str(VERIFY_PY), "--archive",
                           str(missing_dir / archive1.name), "--binary", str(BINARY)], timeout=60)
            check(missing.returncode != 0 and "missing sbom" in missing.stderr,
                  "offline verifier rejects missing release metadata file", missing.stderr[-300:])

            bad_tar_dir = copy_bundle("bad-metadata")
            bad_archive = bad_tar_dir / archive1.name
            with tarfile.open(archive1, "r:gz") as source:
                members = source.getmembers()
                payloads = {m.name: source.extractfile(m).read() for m in members if m.isfile()}
                with tarfile.open(bad_archive, "w:gz") as dest:
                    for member in members:
                        cloned = tarfile.TarInfo(member.name)
                        cloned.type = member.type
                        cloned.mode = member.mode
                        cloned.uid = 0
                        cloned.gid = 0
                        cloned.uname = ""
                        cloned.gname = ""
                        cloned.mtime = 1
                        if member.isdir():
                            dest.addfile(cloned)
                        elif member.isfile():
                            data = payloads[member.name]
                            cloned.size = len(data)
                            dest.addfile(cloned, io.BytesIO(data))
            bad_digest = sha256_file(bad_archive)
            (bad_tar_dir / checksum1.name).write_text(
                f"{bad_digest}  {bad_archive.name}\n", encoding="utf-8")
            bad_sig = run([str(BINARY), "release", "sign", str(bad_archive)],
                          env={**os.environ, "NEVAARIZE_RELEASE_SEED_HEX": TEST_SEED}, timeout=30)
            if bad_sig.returncode == 0:
                (bad_tar_dir / signature1.name).write_text(bad_sig.stdout, encoding="ascii")
            metadata_fail = run([sys.executable, str(VERIFY_PY), "--archive", str(bad_archive),
                                 "--binary", str(BINARY)], timeout=60)
            check(metadata_fail.returncode != 0 and "nondeterministic" in metadata_fail.stderr,
                  "offline verifier rejects nondeterministic archive metadata",
                  metadata_fail.stderr[-300:])

    print("=" * 80)
    print(f"Summary: {passed}/{total} packaging checks passed")
    if passed == total:
        print(f"[PASS] packaging suite: {passed}/{total} checks passed")
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
