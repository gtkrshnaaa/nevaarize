"""Strict zero-external-dependency policy guard for Nevaarize."""

from pathlib import Path

from .build_audit import audit_build_files
from .manifest_audit import audit_manifests
from .source_audit import audit_sources


def audit_source_tree(root: Path) -> list[str]:
    errors: list[str] = []
    errors.extend(audit_manifests(root))
    errors.extend(audit_sources(root))
    errors.extend(audit_build_files(root))
    return errors
