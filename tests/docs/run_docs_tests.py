#!/usr/bin/env python3
"""Deterministic verification for the terminal docs command and module references."""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REGISTRY = ROOT / "core" / "src" / "grammar_registry.cpp"
DOCS_CPP = ROOT / "core" / "src" / "docs.cpp"
STDLIB_DIR = ROOT / "docs" / "stdlib"

EXPECTED_TOPICS = (
    "overview",
    "getting-started",
    "cli",
    "language",
    "types",
    "stdlib",
    "security",
    "environment",
    "testing",
    "internals",
    "aot",
    "development",
    "examples",
    "troubleshooting",
)

TOPIC_MARKERS = {
    "overview": "NEVAARIZE OVERVIEW",
    "getting-started": "GETTING STARTED",
    "cli": "COMMAND-LINE INTERFACE",
    "language": "LANGUAGE REFERENCE",
    "types": "TYPE SYSTEM AND MEMORY MODEL",
    "stdlib": "STANDARD LIBRARY",
    "security": "SECURITY AND SAFETY MODEL",
    "environment": "ENVIRONMENT AND RESOURCE POLICY",
    "testing": "TESTING AND VERIFICATION",
    "internals": "INTERNALS AND ARCHITECTURE",
    "aot": "AOT ELF64 COMPILER",
    "development": "DEVELOPMENT WORKFLOW",
    "examples": "EXAMPLES AND SAMPLES",
    "troubleshooting": "TROUBLESHOOTING AND DIAGNOSTICS",
}

EXPECTED_MODULES = (
    "ai",
    "async",
    "baremetal",
    "buffer",
    "claw",
    "crypto",
    "csv",
    "harness",
    "http",
    "io",
    "json",
    "math",
    "net",
    "orchestrator",
    "regex",
    "simd",
    "string",
    "sync",
    "system",
    "time",
)

FAKE_MISSING_DOCS = "/definitely/missing/nevaarize-docs-root"


def parse_registry() -> dict[str, set[str]]:
    text = REGISTRY.read_text(encoding="utf-8")
    modules: dict[str, set[str]] = {}
    for name, body in re.findall(r'addMethods\("([a-z]+)", \{(.*?)\}\);', text, re.S):
        methods = {item.lower() for item in re.findall(r'"([A-Za-z0-9]+)"', body)}
        modules[name] = methods
    return modules


def parse_aliases() -> dict[str, str]:
    text = DOCS_CPP.read_text(encoding="utf-8")
    aliases: dict[str, str] = {}
    for name, alias_text in re.findall(
        r'\{"([a-z-]+)", "([^"]+)", "[^"]+", &detail::', text
    ):
        for alias in alias_text.split():
            aliases[alias.lower()] = name
    return aliases


def run_docs(binary: Path, args: list[str], env_extra: dict[str, str] | None = None,
              timeout: int = 20) -> tuple[int, str, str]:
    env = dict(os.environ)
    if env_extra:
        env.update(env_extra)
    proc = subprocess.run(
        [str(binary), *args],
        cwd=ROOT,
        env=env,
        capture_output=True,
        text=True,
        timeout=timeout,
    )
    return proc.returncode, proc.stdout, proc.stderr


def output_hygiene(text: str) -> str | None:
    if chr(0x2014) in text:
        return "output contains forbidden em dash character"
    for ch in text:
        if ord(ch) >= 0x1F000:
            return f"output contains emoji-like code point U+{ord(ch):X}"
    if text and not text.endswith("\n"):
        return "output does not end with newline"
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description="Nevaarize terminal docs test suite")
    parser.add_argument("--bin", default="./bin/nevaarize", help="Path to nevaarize binary")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.exists():
        print(f"[x] Binary not found: {binary}", file=sys.stderr)
        return 1

    modules_methods = parse_registry()
    aliases = parse_aliases()
    failures: list[str] = []
    passed = 0
    total = 0

    def check(ok: bool, label: str, detail: str = "") -> None:
        nonlocal passed, total
        total += 1
        if ok:
            passed += 1
            print(f"[PASS] {label}")
        else:
            failures.append(f"{label}: {detail}" if detail else label)
            print(f"[FAIL] {label}")
            if detail:
                print(f"       {detail[:800]}")

    def check_output(label: str, rc: int, stdout: str, stderr: str,
                     expect_rc: int = 0) -> None:
        detail = ""
        if rc != expect_rc:
            detail = f"rc={rc}, expected {expect_rc}; stderr={stderr[:400]}"
        else:
            hygiene = output_hygiene(stdout + stderr)
            if hygiene:
                detail = hygiene
        check(detail == "", label, detail)

    # Registry and embedded/manual metadata baseline.
    check(set(modules_methods) == set(EXPECTED_MODULES),
          "grammar registry exposes 20 expected modules",
          f"registry={sorted(modules_methods)}")
    check(len(modules_methods) == 20, "stdlib module count is 20",
          f"count={len(modules_methods)}")

    rc, stdout, stderr = run_docs(binary, ["docs"])
    check_output("docs index exit and hygiene", rc, stdout, stderr)
    index_ok = all(topic in stdout for topic in EXPECTED_TOPICS) and all(
        module in stdout for module in EXPECTED_MODULES
    ) and "nevaarize docs module <name>" in stdout
    check(index_ok, "docs index lists topics, modules, and commands", stdout[:1200])

    rc_list, list_out, list_err = run_docs(binary, ["docs", "list"])
    check_output("docs list exit and hygiene", rc_list, list_out, list_err)
    check(list_out == stdout, "docs list matches index output")
    list_aliases_ok = all(f"aliases:" in list_out and alias in list_out for alias in ("intro", "quickstart", "commands", "syntax", "faq"))
    check(list_aliases_ok, "docs list displays topic aliases", list_out[:1200])

    # Every topic and canonical marker.
    topic_outputs: dict[str, str] = {}
    for topic in EXPECTED_TOPICS:
        rc, stdout, stderr = run_docs(binary, ["docs", topic])
        check_output(f"topic {topic}", rc, stdout, stderr)
        topic_outputs[topic] = stdout
        marker = TOPIC_MARKERS[topic]
        check(rc == 0 and marker in stdout and len(stdout) > 400,
              f"topic {topic} contains detailed content",
              f"rc={rc}, marker={marker!r}, bytes={len(stdout)}")

    # Every alias resolves to the canonical topic output.
    alias_failures: list[str] = []
    for alias, canonical in sorted(aliases.items()):
        rc, stdout, stderr = run_docs(binary, ["docs", alias])
        if rc != 0 or stdout != topic_outputs.get(canonical, ""):
            alias_failures.append(f"{alias}->{canonical} rc={rc} stderr={stderr[:120]}")
    check(not alias_failures, "all documented topic aliases resolve identically",
          "; ".join(alias_failures[:12]))

    rc, stdout, stderr = run_docs(binary, ["guide", "getting-started"])
    check_output("guide alias exit and hygiene", rc, stdout, stderr)
    check(stdout == topic_outputs["getting-started"], "guide alias matches docs output")
    rc, stdout, stderr = run_docs(binary, ["guide"])
    check_output("guide index exit and hygiene", rc, stdout, stderr)
    check(stdout == list_out, "guide index matches docs list")

    # Module index.
    rc, stdout, stderr = run_docs(binary, ["docs", "modules"])
    check_output("docs modules exit and hygiene", rc, stdout, stderr)
    modules_dir_ok = all(module in stdout for module in EXPECTED_MODULES) and "Standard library modules (20)" in stdout
    check(modules_dir_ok, "docs modules lists all 20 modules", stdout[:1200])

    # Every module fallback summary contains every registered method.
    missing_methods: list[str] = []
    fallback_failures: list[str] = []
    for module in EXPECTED_MODULES:
        rc, stdout, stderr = run_docs(
            binary,
            ["docs", "module", module],
            env_extra={"NEVAARIZE_DOCS_DIR": FAKE_MISSING_DOCS},
        )
        if rc != 0 or f"MODULE: {module}" not in stdout:
            fallback_failures.append(f"{module} rc={rc} stderr={stderr[:120]}")
            continue
        lowered = stdout.lower()
        missing = sorted(method for method in modules_methods[module] if method not in lowered)
        if missing:
            missing_methods.append(f"{module}: {', '.join(missing)}")
        hygiene = output_hygiene(stdout)
        if hygiene:
            fallback_failures.append(f"{module} {hygiene}")
    check(not fallback_failures, "embedded module fallback summaries are valid and clean",
          "; ".join(fallback_failures[:12]))
    check(not missing_methods, "embedded module summaries cover every registered method",
          "; ".join(missing_methods[:12]))

    # Canonical docs/stdlib pages and all module lookup forms.
    canonical_failures: list[str] = []
    for module in EXPECTED_MODULES:
        doc_path = STDLIB_DIR / f"{module}.md"
        if not doc_path.is_file():
            canonical_failures.append(f"missing {doc_path.relative_to(ROOT)}")
            continue
        expected = doc_path.read_text(encoding="utf-8")
        for form in (["docs", "module", module], ["docs", module], ["docs", "stdlib", module]):
            rc, stdout, stderr = run_docs(binary, form)
            if rc != 0 or stdout != expected:
                canonical_failures.append(
                    f"{' '.join(form)} rc={rc} bytes={len(stdout)} expected={len(expected)} stderr={stderr[:120]}"
                )
                break
    check(not canonical_failures, "canonical docs/stdlib pages load for all module lookup forms",
          "; ".join(canonical_failures[:12]))

    # Direct module fallback topic route.
    rc, stdout, stderr = run_docs(
        binary, ["docs", "async"], env_extra={"NEVAARIZE_DOCS_DIR": FAKE_MISSING_DOCS}
    )
    check_output("direct module topic fallback exit", rc, stdout, stderr)
    check("MODULE: async" in stdout and "istask" in stdout.lower(),
          "direct module topic uses embedded fallback when docs dir is missing", stdout[:600])
    rc, stdout, stderr = run_docs(binary, ["guide", "module", "orchestrator"])
    check_output("guide module canonical exit", rc, stdout, stderr)
    check(stdout == (STDLIB_DIR / "orchestrator.md").read_text(encoding="utf-8"),
          "guide module orchestrator matches canonical document")

    # Search behavior.
    rc, stdout, stderr = run_docs(binary, ["docs", "search", "json"])
    check_output("docs search json exit", rc, stdout, stderr)
    check("json" in stdout.lower() and "Found" in stdout, "docs search finds json references", stdout[:800])
    rc, stdout, stderr = run_docs(binary, ["docs", "search", "capability"])
    check_output("docs search capability exit", rc, stdout, stderr)
    check("capability" in stdout.lower() and "Found" in stdout,
          "docs search finds capability references", stdout[:800])
    rc, stdout, stderr = run_docs(binary, ["docs", "search", "nonexistenttermxyz"])
    check_output("docs search no-match exit", rc, stdout, stderr)
    check("No documentation matches" in stdout, "docs search reports no matches", stdout[:400])
    rc, stdout, stderr = run_docs(binary, ["docs", "search"])
    check(rc == 1 and "Usage:" in stderr, "docs search missing query fails with usage",
          f"rc={rc} stderr={stderr[:400]}")

    # Full manual output.
    rc, all_out, all_err = run_docs(binary, ["docs", "all"])
    check_output("docs all exit and hygiene", rc, all_out, all_err)
    all_ok = (
        len(all_out) > 50000
        and all(marker in all_out for marker in TOPIC_MARKERS.values())
        and all(f"MODULE: {module}" in all_out for module in EXPECTED_MODULES)
        and ")NVA_DOC" not in all_out
    )
    check(all_ok, "docs all prints complete embedded manual", f"bytes={len(all_out)}")

    # Help and error paths.
    rc, stdout, stderr = run_docs(binary, ["docs", "--help"])
    check_output("docs --help exit", rc, stdout, stderr)
    check("Usage:" in stdout and "NEVAARIZE_DOCS_DIR" in stdout,
          "docs --help documents usage and env override", stdout[:800])
    for flag in ("--help", "-h"):
        rc, stdout, stderr = run_docs(binary, [flag])
        check_output(f"CLI {flag} exit", rc, stdout, stderr)
        check("docs [topic|command]" in stdout and "guide [topic|command]" in stdout,
              f"CLI {flag} advertises docs and guide commands", stdout[:800])

    for args_, label in (
        (["docs", "not-a-real-topic"], "unknown topic"),
        (["docs", "module", "not-a-real-module"], "unknown module"),
        (["docs", "stdlib", "not-a-real-module"], "unknown stdlib module arg"),
    ):
        rc, stdout, stderr = run_docs(binary, args_)
        check(rc == 1 and "Unknown documentation topic" in stderr and "docs list" in stderr,
              f"docs rejects {label}", f"rc={rc} stderr={stderr[:400]}")
    rc, stdout, stderr = run_docs(binary, ["docs", "module"])
    check(rc == 1 and "Standard library modules (20)" in stdout,
          "docs module without name lists modules and exits 1",
          f"rc={rc} stdout={stdout[:400]} stderr={stderr[:200]}")

    # Script arguments named docs/guide must not be hijacked.
    with tempfile.TemporaryDirectory(prefix="neva-docs-test-") as tmp:
        script = Path(tmp) / "args.nva"
        script.write_text('import stdlib system as sys\nprint(len(sys.args()))\n', encoding="utf-8")
        proc = subprocess.run(
            [str(binary), str(script), "docs", "guide"],
            cwd=ROOT,
            capture_output=True,
            text=True,
            timeout=20,
        )
        check(proc.returncode == 0 and proc.stdout.strip() == "2",
              "script arguments named docs and guide are forwarded",
              f"rc={proc.returncode} stdout={proc.stdout!r} stderr={proc.stderr[:200]}")

    # Repository documentation refresh and hygiene checks.
    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    stdlib_readme = (STDLIB_DIR / "README.md").read_text(encoding="utf-8")
    grammar_spec = (ROOT / "docs" / "spec" / "grammar-syntax.md").read_text(encoding="utf-8")
    getting_started = (ROOT / "docs" / "mddocs" / "GETTINGSTARTED.md").read_text(encoding="utf-8")
    doc_files = [ROOT / "README.md"] + sorted((ROOT / "docs").rglob("*.md")) + sorted((ROOT / "docs").rglob("*.html"))
    doc_problems: list[str] = []
    stale_markers = (
        "nativeSumLoop", "simdInfo", "simdSumLoop", "model train script",
        "nevaarize model train", "nevaarize model run", "model run model.nmod",
        "Early Development", "Only scripts inside", "64 verified example programs",
        "nevaarize.gtkrshnaaa.my.id", "functiontion",
    )
    for path in doc_files:
        text = path.read_text(encoding="utf-8")
        rel = path.relative_to(ROOT)
        if chr(0x2014) in text:
            doc_problems.append(f"{rel}: contains em dash")
        if any(ord(ch) >= 0x1F000 for ch in text):
            doc_problems.append(f"{rel}: contains emoji")
        for marker in stale_markers:
            if marker in text:
                doc_problems.append(f"{rel}: stale marker {marker!r}")
    if "nevaarize docs" not in readme or "nevaarize docs module" not in readme:
        doc_problems.append("README.md: missing terminal docs instructions")
    if "1,266" not in readme and "1266" not in readme:
        doc_problems.append("README.md: missing current 1266 example count")
    if "nevaarize docs" not in getting_started:
        doc_problems.append("docs/mddocs/GETTINGSTARTED.md: missing terminal docs section")
    security_path = ROOT / "docs" / "SECURITY.md"
    if not security_path.is_file():
        doc_problems.append("docs/SECURITY.md: missing canonical security model")
    else:
        security_text = security_path.read_text(encoding="utf-8")
        for heading in (
            "## 1. Scope and Assets",
            "## 2. Trust Boundaries and Controls",
            "## 3. Explicit Non-Goals and Residual Risks",
            "## 4. Deployment Checklist",
            "## 5. Verification Mapping",
        ):
            if heading not in security_text:
                doc_problems.append(f"docs/SECURITY.md: missing section {heading!r}")
        if "docs/SECURITY.md" not in readme:
            doc_problems.append("README.md: missing canonical security model link")
        backend_guide = (ROOT / "docs" / "internals" / "backend-guide.md").read_text(encoding="utf-8")
        if "../SECURITY.md" not in backend_guide:
            doc_problems.append("docs/internals/backend-guide.md: missing security model link")
        product_guide = (ROOT / "docs" / "PRODUCT_HARNESS.md").read_text(encoding="utf-8")
        if "SECURITY.md" not in product_guide:
            doc_problems.append("docs/PRODUCT_HARNESS.md: missing security model link")
        internals_index = (ROOT / "docs" / "internals" / "README.md").read_text(encoding="utf-8")
        if "../SECURITY.md" not in internals_index:
            doc_problems.append("docs/internals/README.md: missing security model link")
        docs_cpp = (ROOT / "core" / "src" / "docs_platform.cpp").read_text(encoding="utf-8")
        if "docs/SECURITY.md" not in docs_cpp:
            doc_problems.append("core/src/docs_platform.cpp: missing security model reference")
        validator_fixtures = []
        fixtures_root = ROOT / "tests" / "validator" / "fixtures"
        for group in ("valid", "invalid"):
            group_dir = fixtures_root / group
            if group_dir.is_dir():
                validator_fixtures.extend(
                    path for path in sorted(group_dir.rglob("*.nva"))
                    if "modules" not in path.relative_to(fixtures_root).parts
                )
        validator_count = len(validator_fixtures)
        plan_text = (ROOT / "docs" / "internals" / "testing-and-hardening-plan.md").read_text(encoding="utf-8")
        if f"{validator_count} deterministic" not in readme and f"{validator_count} deterministic" not in docs_cpp:
            doc_problems.append("README.md or embedded docs: validator fixture count is not derived from fixtures")
        if f"{validator_count} deterministic" not in readme:
            doc_problems.append("README.md: validator fixture count does not match fixtures")
        if f"{validator_count}/{validator_count}" not in plan_text:
            doc_problems.append("docs/internals/testing-and-hardening-plan.md: validator fixture count does not match fixtures")
        if f"validator {validator_count}/{validator_count}" not in docs_cpp:
            doc_problems.append("core/src/docs_platform.cpp: validator fixture count does not match fixtures")
        for stale in ("42 deterministic", "validator 42/42"):
            if stale in readme or stale in plan_text or stale in docs_cpp:
                doc_problems.append(f"documentation contains stale validator count {stale!r}")
    for module in EXPECTED_MODULES:
        if module not in readme:
            doc_problems.append(f"README.md: missing module {module}")
        if module not in stdlib_readme:
            doc_problems.append(f"docs/stdlib/README.md: missing module {module}")
        if module not in grammar_spec:
            doc_problems.append(f"docs/spec/grammar-syntax.md: missing module {module}")
        if not (STDLIB_DIR / f"{module}.md").is_file():
            doc_problems.append(f"docs/stdlib/{module}.md: missing canonical page")
    html_pages = sorted((ROOT / "docs").rglob("*.html"))
    sitemap_path = ROOT / "docs" / "sitemap.xml"
    sitemap_text = sitemap_path.read_text(encoding="utf-8") if sitemap_path.is_file() else ""
    if not sitemap_text:
        doc_problems.append("docs/sitemap.xml: missing sitemap")
    for html_page in html_pages:
        html_text = html_page.read_text(encoding="utf-8")
        rel_html = html_page.relative_to(ROOT).as_posix()
        expected_url = "https://gtkrshnaaa.github.io/nevaarize/" + (
            "" if html_page.name == "index.html" else f"pages/{html_page.name}"
        )
        canonical_match = re.search(r'<link rel="canonical" href="([^"]+)">', html_text)
        og_url_match = re.search(r'<meta property="og:url" content="([^"]+)">', html_text)
        if not canonical_match or canonical_match.group(1) != expected_url:
            doc_problems.append(f"{rel_html}: canonical URL missing or mismatched")
        if not og_url_match or og_url_match.group(1) != expected_url:
            doc_problems.append(f"{rel_html}: og:url missing or mismatched")
        if f"<loc>{expected_url}</loc>" not in sitemap_text:
            doc_problems.append(f"{rel_html}: missing from docs/sitemap.xml")
        for nav_marker in ('class="topbar"', 'id="docsSidebar"', 'id="navFilter"', 'class="skip-link"'):
            if nav_marker not in html_text:
                doc_problems.append(f"{rel_html}: missing navigation marker {nav_marker}")
        for code_marker in ('class="code-block"', 'data-code-copy', 'code-blocks.js'):
            if code_marker not in html_text:
                doc_problems.append(f"{rel_html}: missing code block marker {code_marker}")
        non_ascii = sorted({f"U+{ord(character):04X}" for character in html_text if ord(character) > 127})
        if non_ascii:
            doc_problems.append(f"{rel_html}: non-ASCII characters {', '.join(non_ascii[:6])}")
    check(not doc_problems, "repository documentation is refreshed and hygiene-clean",
          "; ".join(doc_problems[:16]))

    print("=" * 80)
    print(f"Summary: {passed}/{total} docs checks passed")
    if failures:
        for failure in failures:
            print(f"  - {failure}")
        return 1
    print(f"[PASS] docs suite: {passed}/{total} checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
