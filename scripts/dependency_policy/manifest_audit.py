"""Reject dependency manifests, vendored trees, and prebuilt binary libraries."""

from pathlib import Path
import os

from .rules import (
    FORBIDDEN_BINARY_SUFFIXES,
    FORBIDDEN_DIR_NAMES,
    FORBIDDEN_MANIFEST_NAMES,
    FORBIDDEN_MANIFEST_SUFFIXES,
    SKIP_DIR_NAMES,
)


def audit_manifests(root: Path) -> list[str]:
    errors: list[str] = []
    root = root.resolve()
    for dirpath, dirnames, filenames in os.walk(root):
        current = Path(dirpath)
        for name in list(dirnames):
            if name in SKIP_DIR_NAMES:
                dirnames.remove(name)
                continue
            if name.lower() in FORBIDDEN_DIR_NAMES:
                rel = (current / name).relative_to(root)
                errors.append(f"forbidden dependency directory: {rel}")
                dirnames.remove(name)
        for name in filenames:
            lower = name.lower()
            rel = (current / name).relative_to(root)
            if lower in FORBIDDEN_MANIFEST_NAMES or lower.endswith(FORBIDDEN_MANIFEST_SUFFIXES):
                errors.append(f"forbidden dependency manifest: {rel}")
            if Path(name).suffix.lower() in FORBIDDEN_BINARY_SUFFIXES:
                errors.append(f"forbidden prebuilt binary artifact: {rel}")
    return errors
