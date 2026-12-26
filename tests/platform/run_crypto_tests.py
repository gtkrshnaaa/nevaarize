#!/usr/bin/env python3
"""Verify dependency-free asymmetric crypto and X.509 negative fixtures."""

from __future__ import annotations

import argparse
import base64
import json
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ORACLE = ROOT / "tests" / "platform" / "tls_oracle.go"
PROBE = ROOT / "tests" / "tooling" / "crypto_asymmetric_probe.nva"
passed = 0
total = 0


def check(ok: bool, name: str, detail: str = "") -> None:
    global passed, total
    total += 1
    if ok:
        passed += 1
        print(f"[PASS] {name}")
    else:
        suffix = f": {detail}" if detail else ""
        print(f"[FAIL] {name}{suffix}")


def pem_to_der(path: Path) -> bytes:
    lines = [line.strip() for line in path.read_text(encoding="utf-8").splitlines()
             if line.strip() and not line.startswith("-----")]
    return base64.b64decode("".join(lines))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin", default="./bin/nevaarize")
    args = parser.parse_args()
    binary = Path(args.bin)
    if not binary.is_absolute():
        binary = (ROOT / binary).resolve()
    if not binary.is_file():
        print(f"[FAIL] binary not found: {binary}")
        return 1
    with tempfile.TemporaryDirectory(prefix="nva-crypto-") as td:
        tmp = Path(td)
        env = {**os.environ, "GOCACHE": str(tmp / "gocache"),
               "GOPATH": str(tmp / "gopath"), "HOME": str(tmp)}
        oracle = tmp / "tls_oracle"
        build = subprocess.run(["go", "build", "-o", str(oracle), str(ORACLE)],
                               cwd=ROOT, env=env, capture_output=True, text=True, timeout=120)
        check(build.returncode == 0, "Go X.509 fixture oracle builds", build.stderr[:600])
        gen = subprocess.run([str(oracle), "gen", str(tmp)], cwd=ROOT, env=env,
                             capture_output=True, text=True, timeout=30) if build.returncode == 0 else None
        check(gen is not None and gen.returncode == 0 and
              all((tmp / name).is_file() for name in (
                  "ca.der", "leaf.der", "expired.der", "wronghost.der",
                  "critical.der", "badsig.der", "malformed.der")),
              "Go oracle emits valid, expired, hostname, critical-extension, bad-signature, and malformed DER fixtures",
              gen.stderr[:600] if gen else "build failed")
        if build.returncode != 0 or gen is None or gen.returncode != 0:
            return 1

        probe = subprocess.run([str(binary), str(PROBE)], cwd=ROOT,
                               capture_output=True, text=True, timeout=30)
        expected = (
            "x_pub_a_ok=1", "x_pub_b_ok=1",
            "x_shared=4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742",
            "x_shared_ok=1", "ed_pub_ok=1", "ed_sig_ok=1",
            "ed_verify_ok=1", "ed_verify_tamper=0",
            "p_pub_len=65", "p_sig_verify=1", "p_sig_tamper=0",
        )
        check(probe.returncode == 0 and all(line in probe.stdout for line in expected),
              "X25519, Ed25519, and P-256 RFC/property probes pass and reject tampering",
              probe.stdout + probe.stderr)

        hexes = {name: pem_to_der(tmp / f"{name}.pem").hex()
                 for name in ("ca", "server")}
        for name in ("expired", "wronghost", "critical", "badsig", "malformed"):
            hexes[name] = (tmp / f"{name}.der").read_bytes().hex()
        now = int(time.time())
        source = f'''import stdlib crypto as c
ca = c.HexDecode("{hexes['ca']}")
leaf = c.HexDecode("{hexes['server']}")
expired = c.HexDecode("{hexes['expired']}")
wrong = c.HexDecode("{hexes['wronghost']}")
critical = c.HexDecode("{hexes['critical']}")
badsig = c.HexDecode("{hexes['badsig']}")
malformed = c.HexDecode("{hexes['malformed']}")
print("valid=" + c.X509Verify(leaf, ca, "localhost", {now}))
print("wronghost=" + c.X509Verify(wrong, ca, "localhost", {now}))
print("expired=" + c.X509Verify(expired, ca, "localhost", {now}))
print("critical=" + c.X509Verify(critical, ca, "localhost", {now}))
print("badsig=" + c.X509Verify(badsig, ca, "localhost", {now}))
print("malformed=" + c.X509Verify(malformed, ca, "localhost", {now}))
print("wrongroot=" + c.X509Verify(leaf, expired, "localhost", {now}))
ok = 1
for (i in Range(0, 16)) {{
    s1 = c.RandomBytes(32)
    s2 = c.RandomBytes(32)
    p1 = c.X25519Public(s1)
    p2 = c.X25519Public(s2)
    if (c.X25519Shared(s1, p2) != c.X25519Shared(s2, p1)) {{ ok = 0 }}
    seed = c.RandomBytes(32)
    pub = c.Ed25519Public(seed)
    msg = "message-" + i
    sig = c.Ed25519Sign(seed, msg)
    if (c.Ed25519Verify(pub, msg, sig) != 1 or c.Ed25519Verify(pub, msg + "x", sig) != 0) {{ ok = 0 }}
    pv = c.RandomBytes(32)
    pubp = c.P256Public(pv)
    sigp = c.P256Sign(pv, msg)
    if (c.P256Verify(pubp, msg, sigp) != 1 or c.P256Verify(pubp, msg + "x", sigp) != 0) {{ ok = 0 }}
}}
print("random_props=" + ok)
print("done")
'''
        script = tmp / "crypto_fixture.nva"
        script.write_text(source, encoding="utf-8")
        run = subprocess.run([str(binary), str(script)], cwd=ROOT,
                             capture_output=True, text=True, timeout=30)
        out = run.stdout
        check(run.returncode == 0 and "valid=1" in out and "wronghost=0" in out
              and "expired=0" in out and "critical=0" in out and "badsig=0" in out
              and "malformed=0" in out and "wrongroot=0" in out and "done" in out,
              "X.509 validation accepts valid chain and rejects hostname, expiry, critical extension, signature, malformed DER, and wrong root",
              out + run.stderr)
        check(run.returncode == 0 and "random_props=1" in out,
              "randomized X25519 agreement, Ed25519 signatures, and P-256 signatures pass property checks",
              out[-600:] + run.stderr)

        # Malformed inputs must never crash or accept invalid lengths.
        fuzz_script = tmp / "crypto_bad.nva"
        fuzz_script.write_text('''import stdlib crypto as c
p = 0
for (i in Range(0, 64)) {
    b = c.RandomBytes(i % 40)
    if (c.X509Verify(b, b, "x", 1700000000) == 0) { p = p + 1 }
    if (c.P256Verify(b, "m", b) == 0) { p = p + 1 }
    if (c.Ed25519Verify(b, "m", b) == 0) { p = p + 1 }
}
print("rejects=" + p)
''', encoding="utf-8")
        bad = subprocess.run([str(binary), str(fuzz_script)], cwd=ROOT,
                             capture_output=True, text=True, timeout=30)
        check(bad.returncode == 0 and "rejects=192" in bad.stdout,
              "malformed DER/key lengths are rejected deterministically without crashes",
              bad.stdout + bad.stderr)

        docs = ((ROOT / "docs" / "stdlib" / "crypto.md").read_text(encoding="utf-8") +
                (ROOT / "docs" / "SECURITY.md").read_text(encoding="utf-8")).lower()
        check(all(token in docs for token in (
            "x25519", "p-256", "ed25519", "x.509", "constant-time", "tls 1.3")),
            "crypto, X.509, and TLS primitives are documented", "missing crypto documentation markers")

    print("=" * 80)
    print(f"Summary: {passed}/{total} crypto checks passed")
    if passed == total:
        print(f"[PASS] crypto suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] crypto suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
