#!/usr/bin/env python3
"""G007 native Linux scripting and automation stdlib verification suite."""

import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "bin" / "nevaarize"

CASES = {
    "path_helpers": """
import stdlib system as sys

function main(): void {
    print(sys.join("/tmp/a", "b/c.txt"))
    print(sys.join("/tmp/a", "/abs/file.nva"))
    print(sys.dirname("/tmp/foo/bar.nva"))
    print(sys.dirname("bar.nva"))
    print(sys.basename("/tmp/foo/bar.nva"))
    print(sys.ext("/tmp/foo/bar.nva"))
    print(sys.ext("/tmp/foo/.hidden"))
    print(sys.normalize("/tmp//a/./b/../c.txt"))
    print(sys.abs("docs/index.html"))
}

main()
""",
    "fs_and_glob": """
import stdlib system as sys

function main(): void {
    base = sys.join(sys.tempDir(), "nvaG007FsTest")
    sys.removeAll(base)
    sys.mkdirAll(sys.join(base, "sub/deep"))
    f1 = sys.join(base, "sub/one.nva")
    f2 = sys.join(base, "sub/deep/two.nva")
    f3 = sys.join(base, "note.txt")
    print(sys.writeAtomic(f1, "line1\\nline2\\r\\nline3"))
    print(sys.writeAtomic(f2, "deep"))
    print(sys.writeAtomic(f3, "text"))
    print(sys.exists(f1))
    print(sys.exists(sys.join(base, "missing.nva")))
    lines = sys.readLines(f1)
    print(len(lines))
    print(lines[1])
    cp = sys.join(base, "copied.nva")
    print(sys.copy(f1, cp))
    mv = sys.join(base, "moved.nva")
    print(sys.move(cp, mv))
    print(sys.exists(cp))
    print(sys.exists(mv))
    tf = sys.tempFile("nvag007")
    print(sys.exists(tf))
    print(sys.remove(tf))
    nvas = sys.glob(sys.join(base, "**/*.nva"))
    print(len(nvas))
    walked = sys.walk(base)
    print(len(walked))
    sys.removeAll(base)
}

main()
""",
    "string_format_and_template": """
import stdlib string as str

function main(): void {
    print(str.format("name={} count={} ok={} rate={}", ["nva", 7, true, 1.5]))
    print(str.format("{1}-{0} {{raw}}", ["b", "a"]))
    print(str.format("keep={}", []))
    print(str.template("host={{host}} port={{ port }} missing={{unknown}}", {"host": "127.0.0.1", "port": 8080}))
}

main()
""",
    "cli_parse_args": """
import stdlib system as sys

function main(): void {
    p = sys.parseArgs(["--verbose", "--no-color", "--out=out.log", "-qh", "src.nva", "--", "--literal"])
    print(p["help"])
    print(p["error"])
    print(len(p["positionals"]))
    print(p["positionals"][0])
    print(p["positionals"][1])
    print(p["flags"]["verbose"])
    print(p["flags"]["color"])
    print(p["flags"]["out"])
    print(p["flags"]["q"])
    bad = sys.parseArgs(["--=oops"])
    print(len(bad["error"]) > 0)
}

main()
""",
    "cli_parse_command_and_help": """
import stdlib system as sys

function main(): void {
    specs = {
        "serve": "Start HTTP server",
        "make": "Generate project files",
        "status": "Inspect runtime state"
    }
    p = sys.parseCommand(["serve", "app", "--port", "8080", "--mode=prod", "--no-reload", "-v", "--", "--raw"], specs)
    print(p["command"])
    print(p["known"])
    print(p["help"])
    print(p["error"])
    print(len(p["args"]))
    print(p["args"][0])
    print(p["args"][1])
    print(p["flags"]["port"])
    print(p["flags"]["mode"])
    print(p["flags"]["reload"])
    print(p["flags"]["v"])

    unk = sys.parseCommand(["bogus"], specs)
    print(unk["known"])
    print(len(unk["error"]) > 0)

    hlp = sys.parseCommand(["--help"], specs)
    print(hlp["help"])
    print(hlp["error"])

    text = sys.formatHelp("tool", "Example CLI utility", specs)
    print(len(text) > 0)
}

main()
""",
    "process_capture_and_timeout": """
import stdlib system as sys

function main(): void {
    r = sys.capture("/bin/sh", ["-c", "printf hello; printf warn >&2; exit 0"], 2000)
    print(r["exitCode"])
    print(r["stdout"])
    print(r["stderr"])
    print(r["timedOut"])
    fail = sys.capture("/bin/sh", ["-c", "exit 9"], 2000)
    print(fail["exitCode"])
    slow = sys.capture("/bin/sh", ["-c", "sleep 2"], 120)
    print(slow["timedOut"])
    print(slow["exitCode"])
}

main()
""",
}


def run_engine(script: Path, mode: str) -> str:
    cmd = [str(BIN)]
    if mode == "no-opt":
        cmd.append("--jit-no-opt")
    elif mode == "eval-oracle":
        cmd.append("--eval-oracle")
    cmd.append(str(script))
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=30)
    if proc.returncode != 0:
        raise RuntimeError(f"{mode} failed ({proc.returncode}): {proc.stderr.strip()}")
    return proc.stdout


def main() -> int:
    passed = 0
    total = 0
    with tempfile.TemporaryDirectory(prefix="nva_g007_tests_") as td:
        workdir = Path(td)
        for name, source in CASES.items():
            total += 1
            script = workdir / f"{name}.nva"
            script.write_text(source.lstrip(), encoding="utf-8")
            try:
                jit_out = run_engine(script, "jit")
                noopt_out = run_engine(script, "no-opt")
                eval_out = run_engine(script, "eval-oracle")
                if jit_out != noopt_out or jit_out != eval_out:
                    print(f"[FAIL] {name}: engine output mismatch")
                    print(f"  jit={jit_out!r}")
                    print(f"  no-opt={noopt_out!r}")
                    print(f"  eval={eval_out!r}")
                    return 1
                print(f"[PASS] {name} (jit == no-opt == eval-oracle)")
                passed += 1
            except Exception as exc:
                print(f"[FAIL] {name}: {exc}")
                return 1

    print(f"\n[SUMMARY] G007 scripting suite: {passed}/{total}")
    return 0 if passed == total else 1


if __name__ == "__main__":
    raise SystemExit(main())
