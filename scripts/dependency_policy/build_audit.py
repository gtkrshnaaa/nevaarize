"""Audit Makefile flags, include paths, and dependency acquisition patterns."""

from pathlib import Path
import re

from .rules import (
    ALLOWED_BASELINE_ARCH,
    ALLOWED_INCLUDE_FLAG_VALUES,
    FORBIDDEN_BUILD_TOKENS,
)

MARCH_RE = re.compile(r"-march=([^\s]+)")
STANDARD_FLAG_RE = re.compile(r"(?:^|\s)-std=([^\s\"']+)")
MTUNE_RE = re.compile(r"-mtune=([^\s]+)")
INCLUDE_FLAG_RE = re.compile(r"(?:^|\s)-I([^\s\"']+)")
LIB_FLAG_RE = re.compile(r"(?<!\S)-l[A-Za-z0-9_+.-]+")
FORBIDDEN_FLAG_RE = re.compile(
    r"(?:^|\s)(?:-isystem|-idirafter|-iquote|-include|-imacros|"
    r"-nostdinc|-nostdinc\+\+|--sysroot|-Wl,|-Xlinker)"
)
BASELINE_RE = re.compile(
    r"^\s*BASELINE_ARCH\s*\?=\s*" + re.escape(ALLOWED_BASELINE_ARCH) + r"\s*$", re.MULTILINE
)


def is_policy_definition_line(line: str) -> bool:
    return line.lstrip().startswith("POLICY_FORBIDDEN_FLAGS")


def audit_makefile(root: Path) -> list[str]:
    makefile = root / "Makefile"
    if not makefile.is_file():
        return [f"Makefile missing at {root}"]
    text = makefile.read_text(encoding="utf-8", errors="replace")
    errors: list[str] = []

    if not BASELINE_RE.search(text):
        errors.append(f"Makefile: BASELINE_ARCH must be pinned to {ALLOWED_BASELINE_ARCH}")
    for required in ("-fstack-protector-strong", "-D_FORTIFY_SOURCE=2"):
        if required not in text:
            errors.append(f"Makefile: missing required hardening flag: {required}")
    if "scripts/check_dependencies.py --source-only" not in text:
        errors.append("Makefile: missing parse-time dependency source guard")
    if "scripts/check_dependencies.py --binary" not in text:
        errors.append("Makefile: missing post-link dependency binary guard")

    march_values: list[str] = []
    mtune_values: list[str] = []
    standard_values: list[str] = []
    for lineno, line in enumerate(text.splitlines(), 1):
        if is_policy_definition_line(line):
            continue
        stripped = line.lstrip()
        if stripped.startswith(("#", "-include ", "include ")):
            continue
        lower = line.lower()
        for token in FORBIDDEN_BUILD_TOKENS:
            if token in lower:
                errors.append(f"Makefile:{lineno}: forbidden dependency/build token: {token}")
        march_values.extend(MARCH_RE.findall(line))
        mtune_values.extend(MTUNE_RE.findall(line))
        standard_values.extend(STANDARD_FLAG_RE.findall(line))
        if FORBIDDEN_FLAG_RE.search(line):
            errors.append(f"Makefile:{lineno}: forbidden external compiler/include flag")
        for flag in LIB_FLAG_RE.findall(line):
            errors.append(f"Makefile:{lineno}: explicit library link flag is forbidden: {flag}")
        for value in INCLUDE_FLAG_RE.findall(line):
            if value not in ALLOWED_INCLUDE_FLAG_VALUES:
                errors.append(f"Makefile:{lineno}: external include path is forbidden: -I{value}")

    if not march_values:
        errors.append("Makefile: missing baseline -march flag")
    for value in march_values:
        if value not in {"$(BASELINE_ARCH)", ALLOWED_BASELINE_ARCH}:
            errors.append(f"Makefile: forbidden -march value: {value}")
    if not mtune_values:
        errors.append("Makefile: missing -mtune=generic baseline flag")
    for value in mtune_values:
        if value != "generic":
            errors.append(f"Makefile: forbidden -mtune value: {value}")
    if not standard_values:
        errors.append("Makefile: missing -std=c++26 language standard flag")
    for value in standard_values:
        if value != "c++26":
            errors.append(f"Makefile: C++ standard flag must be -std=c++26 (found -std={value})")
    return errors


def audit_build_files(root: Path) -> list[str]:
    errors = audit_makefile(root)
    scripts_dir = root / "scripts"
    if scripts_dir.is_dir():
        for script in sorted(scripts_dir.glob("*.sh")):
            text = script.read_text(encoding="utf-8", errors="replace").lower()
            for token in FORBIDDEN_BUILD_TOKENS:
                if token in text:
                    errors.append(f"{script.relative_to(root)}: forbidden dependency/build token: {token}")
    return errors
