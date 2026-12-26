#!/usr/bin/env python3
"""Create deterministic Nevaarize release archive, checksum, and manifest."""

from __future__ import annotations

import argparse
import gzip
import hashlib
import json
import os
import sys
import tarfile
import tempfile
from pathlib import Path


def fail(message: str) -> int:
    print(f"[x] {message}", file=sys.stderr)
    return 1


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        while True:
            chunk = handle.read(1024 * 1024)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest()


def write_atomic(path: Path, data: bytes) -> None:
    fd, temporary = tempfile.mkstemp(prefix=f".{path.name}.", suffix=".tmp", dir=str(path.parent))
    try:
        with os.fdopen(fd, "wb") as handle:
            handle.write(data)
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(temporary, path)
    except Exception:
        try:
            os.unlink(temporary)
        except OSError:
            pass
        raise


def file_mode(relative: str) -> int:
    return 0o755 if relative == "bin/nevaarize" else 0o644


def add_directory(tar: tarfile.TarFile, name: str) -> None:
    info = tarfile.TarInfo(name)
    info.type = tarfile.DIRTYPE
    info.mode = 0o755
    info.uid = 0
    info.gid = 0
    info.uname = ""
    info.gname = ""
    info.mtime = 0
    info.size = 0
    tar.addfile(info)


def add_file(tar: tarfile.TarFile, path: Path, arcname: str, mode: int) -> None:
    info = tarfile.TarInfo(arcname)
    info.type = tarfile.REGTYPE
    info.mode = mode
    info.uid = 0
    info.gid = 0
    info.uname = ""
    info.gname = ""
    info.mtime = 0
    info.size = path.stat().st_size
    with path.open("rb") as handle:
        tar.addfile(info, handle)


def create_archive(stage: Path, package_name: str, archive_path: Path) -> None:
    directories: list[str] = []
    files: list[Path] = []
    for entry in sorted(stage.rglob("*"), key=lambda item: item.as_posix()):
        if entry.is_symlink():
            raise ValueError(f"Symlink not allowed in package: {entry}")
        relative = entry.relative_to(stage).as_posix()
        if entry.is_dir():
            directories.append(relative)
        elif entry.is_file():
            files.append(entry)
        else:
            raise ValueError(f"Unsupported package entry type: {entry}")

    fd, temporary = tempfile.mkstemp(prefix=f".{archive_path.name}.", suffix=".tmp",
                                     dir=str(archive_path.parent))
    os.close(fd)
    try:
        with open(temporary, "wb") as raw:
            with gzip.GzipFile(filename="", mode="wb", fileobj=raw, mtime=0,
                               compresslevel=9) as compressed:
                with tarfile.open(fileobj=compressed, mode="w", format=tarfile.GNU_FORMAT) as tar:
                    add_directory(tar, package_name)
                    for directory in directories:
                        add_directory(tar, f"{package_name}/{directory}")
                    for path in files:
                        relative = path.relative_to(stage).as_posix()
                        add_file(tar, path, f"{package_name}/{relative}", file_mode(relative))
        os.replace(temporary, archive_path)
    except Exception:
        try:
            os.unlink(temporary)
        except OSError:
            pass
        raise


def main() -> int:
    parser = argparse.ArgumentParser(description="Create deterministic Nevaarize release artifacts")
    parser.add_argument("--stage", required=True)
    parser.add_argument("--package-name", required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument("--output-dir", required=True)
    args = parser.parse_args()

    stage = Path(args.stage).resolve()
    output_dir = Path(args.output_dir).resolve()
    package_name = args.package_name
    if not stage.is_dir():
        return fail(f"Stage directory does not exist: {stage}")
    if not output_dir.is_dir():
        return fail(f"Output directory does not exist: {output_dir}")
    if not package_name or "/" in package_name or ".." in package_name:
        return fail("Invalid package name")

    binary = stage / "bin" / "nevaarize"
    if not binary.is_file() or not os.access(binary, os.X_OK):
        return fail(f"Packaged binary is missing or not executable: {binary}")

    try:
        payload = sorted(
            path.relative_to(stage).as_posix()
            for path in stage.rglob("*")
            if path.is_file() and not path.is_symlink()
        )
        sbom_components = []
        for relative in payload:
            file_path = stage / relative
            sbom_components.append({
                "name": relative,
                "sha256": sha256_file(file_path),
                "size": file_path.stat().st_size,
                "type": "file",
            })
        sbom = {
            "bomFormat": "Nevaarize-SBOM",
            "specVersion": "1.0",
            "metadata": {
                "name": "nevaarize",
                "version": args.version,
                "target": "linux-x86_64",
                "baseline": "x86-64-v2",
                "externalDependencies": [],
            },
            "components": sbom_components,
        }
        sbom_text = json.dumps(sbom, indent=2, sort_keys=True) + "\n"
        sbom_path = stage / "sbom.json"
        sbom_path.write_text(sbom_text, encoding="utf-8")
        os.chmod(sbom_path, 0o644)
        payload = sorted(
            path.relative_to(stage).as_posix()
            for path in stage.rglob("*")
            if path.is_file() and not path.is_symlink()
        )
        manifest = {
            "baseline": "x86-64-v2",
            "binary": {
                "path": "bin/nevaarize",
                "sha256": sha256_file(binary),
                "size": binary.stat().st_size,
            },
            "files": payload,
            "name": "nevaarize",
            "target": "linux-x86_64",
            "version": args.version,
            "sbom": "sbom.json",
        }
        manifest_text = json.dumps(manifest, indent=2, sort_keys=True) + "\n"
        manifest_path = stage / "manifest.json"
        manifest_path.write_text(manifest_text, encoding="utf-8")
        os.chmod(manifest_path, 0o644)

        archive_name = f"{package_name}.tar.gz"
        archive_path = output_dir / archive_name
        create_archive(stage, package_name, archive_path)
        archive_sha = sha256_file(archive_path)
        checksum_path = output_dir / f"{archive_name}.sha256"
        write_atomic(checksum_path, f"{archive_sha}  {archive_name}\n".encode("utf-8"))
        external_manifest_path = output_dir / f"{package_name}.manifest.json"
        write_atomic(external_manifest_path, manifest_text.encode("utf-8"))
        external_sbom_path = output_dir / f"{package_name}.sbom.json"
        write_atomic(external_sbom_path, sbom_text.encode("utf-8"))
    except Exception as exc:
        return fail(f"Release packaging failed: {exc}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
