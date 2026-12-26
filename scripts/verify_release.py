#!/usr/bin/env python3
"""Offline verification for signed deterministic Nevaarize release bundles."""

from __future__ import annotations

import argparse
import gzip
import hashlib
import io
import json
import os
import subprocess
import sys
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HEX = set("0123456789abcdefABCDEF")


def fail(message: str) -> int:
    print(f"[FAIL] {message}", file=sys.stderr)
    return 1


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def valid_hex(value: str, length: int) -> bool:
    return len(value) == length and all(ch in HEX for ch in value)


def derive_paths(archive: Path) -> dict[str, Path]:
    name = archive.name
    if not name.endswith(".tar.gz"):
        raise ValueError("archive name must end with .tar.gz")
    package_name = name[:-7]
    base = archive.parent
    return {
        "checksum": base / f"{name}.sha256",
        "signature": base / f"{name}.sig",
        "public": base / f"{package_name}.pub",
        "manifest": base / f"{package_name}.manifest.json",
        "sbom": base / f"{package_name}.sbom.json",
        "package_name": package_name,
    }


def verify(args: argparse.Namespace) -> int:
    archive = Path(args.archive).resolve()
    if not archive.is_file():
        return fail(f"archive missing: {archive}")
    try:
        paths = derive_paths(archive)
    except ValueError as exc:
        return fail(str(exc))
    overrides = {
        "checksum": args.checksum,
        "signature": args.signature,
        "public": args.public_key,
        "manifest": args.manifest,
        "sbom": args.sbom,
    }
    for key, override in overrides.items():
        if override:
            paths[key] = Path(override).resolve()
    for key in ("checksum", "signature", "public", "manifest", "sbom"):
        if not paths[key].is_file():
            return fail(f"missing {key} file: {paths[key]}")
        if paths[key].is_symlink():
            return fail(f"{key} file must not be a symlink: {paths[key]}")
    archive_data = archive.read_bytes()
    digest = sha256_bytes(archive_data)

    checksum_text = paths["checksum"].read_text(encoding="utf-8")
    expected_checksum = f"{digest}  {archive.name}\n"
    if checksum_text != expected_checksum:
        return fail("archive checksum file does not match archive digest")

    signature = paths["signature"].read_text(encoding="ascii", errors="strict").strip()
    public_key = paths["public"].read_text(encoding="ascii", errors="strict").strip()
    if not valid_hex(signature, 128):
        return fail("signature file must contain 128 hex characters")
    if not valid_hex(public_key, 64):
        return fail("public key file must contain 64 hex characters")

    manifest = json.loads(paths["manifest"].read_text(encoding="utf-8"))
    sbom = json.loads(paths["sbom"].read_text(encoding="utf-8"))
    package_name = paths["package_name"]
    manifest_text = paths["manifest"].read_text(encoding="utf-8")
    sbom_text = paths["sbom"].read_text(encoding="utf-8")
    if manifest.get("name") != "nevaarize" or manifest.get("target") != "linux-x86_64" \
            or manifest.get("baseline") != "x86-64-v2":
        return fail("manifest identity or target metadata invalid")
    if manifest.get("sbom") != "sbom.json":
        return fail("manifest missing sbom reference")
    if sbom.get("bomFormat") != "Nevaarize-SBOM" or sbom.get("specVersion") != "1.0":
        return fail("SBOM format metadata invalid")
    metadata = sbom.get("metadata", {})
    if metadata.get("name") != "nevaarize" or metadata.get("version") != manifest.get("version") \
            or metadata.get("target") != "linux-x86_64" or metadata.get("baseline") != "x86-64-v2" \
            or metadata.get("externalDependencies") != []:
        return fail("SBOM metadata does not match release manifest")

    try:
        with tarfile.open(fileobj=io.BytesIO(archive_data), mode="r:gz") as tar:
            members = tar.getmembers()
            names = [member.name for member in members]
            if len(names) != len(set(names)):
                return fail("archive contains duplicate member paths")
            prefix = package_name + "/"
            for member in members:
                if member.name != package_name and not member.name.startswith(prefix):
                    return fail(f"unexpected archive prefix: {member.name}")
                if member.name.startswith("/") or ".." in Path(member.name).parts:
                    return fail(f"unsafe archive member path: {member.name}")
                if member.mtime != 0 or member.uid != 0 or member.gid != 0 \
                        or member.uname != "" or member.gname != "":
                    return fail(f"nondeterministic archive metadata: {member.name}")
                if member.name == package_name:
                    if not member.isdir() or (member.mode & 0o777) != 0o755:
                        return fail("archive root directory metadata invalid")
                    continue
                if member.isdir():
                    if (member.mode & 0o777) != 0o755:
                        return fail(f"directory mode invalid: {member.name}")
                    continue
                if not member.isfile():
                    return fail(f"unsupported archive member type: {member.name}")
                expected_mode = 0o755 if member.name.endswith("/bin/nevaarize") else 0o644
                if (member.mode & 0o777) != expected_mode:
                    return fail(f"file mode invalid: {member.name}")
            file_payload = sorted(member.name[len(prefix):] for member in members
                                  if member.isfile() and member.name != f"{prefix}manifest.json")
            if file_payload != manifest.get("files"):
                return fail("archive payload does not match manifest files list")
            if "manifest.json" not in names and f"{prefix}manifest.json" not in names:
                return fail("archive missing internal manifest.json")
            internal_manifest = tar.extractfile(f"{prefix}manifest.json").read().decode("utf-8")
            if internal_manifest != manifest_text:
                return fail("internal and external manifests differ")
            if f"{prefix}sbom.json" not in names:
                return fail("archive missing sbom.json")
            internal_sbom = tar.extractfile(f"{prefix}sbom.json").read().decode("utf-8")
            if internal_sbom != sbom_text:
                return fail("internal and external SBOM differ")
            binary_member = tar.extractfile(f"{prefix}bin/nevaarize")
            if binary_member is None:
                return fail("archive missing bin/nevaarize")
            binary_data = binary_member.read()
            if manifest.get("binary", {}).get("sha256") != sha256_bytes(binary_data) \
                    or manifest.get("binary", {}).get("size") != len(binary_data):
                return fail("binary manifest metadata does not match archive payload")
            expected_components = sorted(set(file_payload) - {"sbom.json"})
            components = sbom.get("components", [])
            if [component.get("name") for component in components] != expected_components:
                return fail("SBOM component ordering or membership mismatch")
            for component in components:
                relative = component.get("name", "")
                member_name = f"{prefix}{relative}"
                extracted = tar.extractfile(member_name)
                if extracted is None:
                    return fail(f"SBOM references missing archive member: {relative}")
                content = extracted.read()
                if component.get("sha256") != sha256_bytes(content) \
                        or component.get("size") != len(content) or component.get("type") != "file":
                    return fail(f"SBOM hash or size mismatch for {relative}")
    except (tarfile.TarError, OSError, EOFError, KeyError, json.JSONDecodeError) as exc:
        return fail(f"malformed archive, manifest, or SBOM: {exc}")

    binary = Path(args.binary).resolve()
    if not binary.is_file():
        return fail(f"verifier binary missing: {binary}")
    verify_proc = subprocess.run(
        [str(binary), "release", "verify", str(archive), signature, public_key],
        cwd=ROOT, capture_output=True, text=True, timeout=30,
    )
    if verify_proc.returncode != 0 or "[OK] release signature verified" not in verify_proc.stdout:
        return fail(f"Ed25519 release signature verification failed: {verify_proc.stderr.strip()}")
    print(f"[OK] release verified: {archive.name} signature, checksum, manifest, SBOM, and archive metadata")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify a signed deterministic Nevaarize release offline")
    parser.add_argument("--archive", required=True, help="release archive .tar.gz")
    parser.add_argument("--binary", default=str(ROOT / "bin" / "nevaarize"),
                        help="Nevaarize verifier binary")
    parser.add_argument("--checksum")
    parser.add_argument("--signature")
    parser.add_argument("--public-key")
    parser.add_argument("--manifest")
    parser.add_argument("--sbom")
    args = parser.parse_args()
    return verify(args)


if __name__ == "__main__":
    sys.exit(main())
