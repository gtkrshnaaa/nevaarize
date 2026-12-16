"""Audit C/C++ includes, local include resolution, and forbidden loading APIs."""

from pathlib import Path
import os
import re

from .rules import (
    ALLOWED_ANGLE_HEADERS,
    ALLOWED_PROJECT_INCLUDE_DIRS,
    FORBIDDEN_SOURCE_TOKENS,
    SKIP_DIR_NAMES,
)

SOURCE_SUFFIXES = frozenset({".cpp", ".hpp", ".cc", ".cxx", ".c", ".h"})
BLOCK_COMMENT_RE = re.compile(r"/\*.*?\*/", re.DOTALL)
LINE_COMMENT_RE = re.compile(r"//[^\n]*")
STRING_RE = re.compile(r'"(?:\\.|[^"\\])*"')
INCLUDE_RE = re.compile(r"^\s*#\s*([A-Za-z_]+)\b(.*)$")
PRAGMA_COMMENT_RE = re.compile(r"^\s*#\s*pragma\s+comment\s*\(", re.IGNORECASE)


def iter_source_files(root: Path):
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(name for name in dirnames if name not in SKIP_DIR_NAMES)
        for filename in sorted(filenames):
            path = Path(dirpath) / filename
            if path.suffix.lower() in SOURCE_SUFFIXES:
                yield path


def strip_block_comments_keep_lines(text: str) -> str:
    return BLOCK_COMMENT_RE.sub(lambda m: "\n" * m.group(0).count("\n"), text)


def resolve_local_include(root: Path, source: Path, target: str) -> Path | None:
    if target.startswith(("/", "\\")) or re.match(r"^[A-Za-z]:", target):
        return None
    if "\\" in target or ".." in Path(target).parts:
        return None
    candidates = [source.parent / target]
    candidates.extend(root / include_dir / target for include_dir in ALLOWED_PROJECT_INCLUDE_DIRS)
    for candidate in candidates:
        try:
            resolved = candidate.resolve()
            resolved.relative_to(root.resolve())
        except (OSError, ValueError):
            continue
        if resolved.is_file():
            return resolved
    return None


def audit_include_line(root: Path, source: Path, line: str, lineno: int) -> list[str]:
    match = INCLUDE_RE.match(line)
    if not match:
        return []
    directive = match.group(1)
    rest = match.group(2).strip()
    if directive in {"include_next", "import"}:
        return [f"{source.relative_to(root)}:{lineno}: forbidden preprocessor directive #{directive}"]
    if directive != "include":
        return []
    if rest.startswith("<"):
        end = rest.find(">")
        if end < 0:
            return [f"{source.relative_to(root)}:{lineno}: malformed angle include"]
        target = rest[1:end].strip()
        if target not in ALLOWED_ANGLE_HEADERS:
            return [f"{source.relative_to(root)}:{lineno}: external include not allowed: <{target}>"]
        return []
    if rest.startswith('"'):
        end = rest.find('"', 1)
        if end < 0:
            return [f"{source.relative_to(root)}:{lineno}: malformed quoted include"]
        target = rest[1:end]
        if resolve_local_include(root, source, target) is None:
            return [f"{source.relative_to(root)}:{lineno}: quoted include must resolve inside repo: \"{target}\""]
        return []
    return [f"{source.relative_to(root)}:{lineno}: computed includes are forbidden"]


def audit_header_shadowing(root: Path) -> list[str]:
    errors: list[str] = []
    for include_dir in ALLOWED_PROJECT_INCLUDE_DIRS:
        for header in sorted(ALLOWED_ANGLE_HEADERS):
            candidate = root / include_dir / header
            if candidate.is_file():
                errors.append(
                    f"project header shadows allowlisted system header: "
                    f"{candidate.relative_to(root)}"
                )
    return errors


def audit_sources(root: Path) -> list[str]:
    errors: list[str] = audit_header_shadowing(root.resolve())
    root = root.resolve()
    for source in iter_source_files(root):
        text = source.read_text(encoding="utf-8", errors="replace")
        cleaned_header = strip_block_comments_keep_lines(text)
        for lineno, line in enumerate(cleaned_header.splitlines(), 1):
            if PRAGMA_COMMENT_RE.match(line):
                errors.append(f"{source.relative_to(root)}:{lineno}: forbidden pragma comment library directive")
                continue
            errors.extend(audit_include_line(root, source, line, lineno))

        cleaned = BLOCK_COMMENT_RE.sub(" ", text)
        cleaned = LINE_COMMENT_RE.sub(" ", cleaned)
        cleaned = STRING_RE.sub('""', cleaned)
        for token in FORBIDDEN_SOURCE_TOKENS:
            if re.search(rf"\b{re.escape(token)}\b", cleaned):
                errors.append(f"{source.relative_to(root)}: forbidden dynamic loading API: {token}")
    return errors
