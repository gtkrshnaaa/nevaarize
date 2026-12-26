#!/usr/bin/env python3
"""Verify durable WAL cache, queue, session store, recovery, and fault handling."""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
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


def run_script(binary: Path, tmp: Path, name: str, source: str) -> tuple[int, str, str]:
    path = tmp / f"{name}.nva"
    path.write_text(source, encoding="utf-8")
    proc = subprocess.run([str(binary), str(path)], cwd=ROOT, capture_output=True, text=True, timeout=20)
    return proc.returncode, proc.stdout, proc.stderr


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
    with tempfile.TemporaryDirectory(prefix="nva-store-") as td:
        tmp = Path(td)
        store_dir = tmp / "store"
        rc, out, err = run_script(binary, tmp, "lifecycle", f'''import stdlib harness as h
import stdlib system as sys
s = h.StoreOpen("{store_dir}")
if (s <= 0) {{ print("OPENERR:" + h.StoreLastError()); sys.exit(1) }}
print("setcache=" + h.CacheSet(s, "k", "v1", 0))
print("setsession=" + h.SessionSet(s, "sid", "alice"))
id1 = h.QueuePush(s, "q", "one")
id2 = h.QueuePush(s, "q", "two")
print("ids=" + id1 + ":" + id2)
print("cache=" + h.CacheGet(s, "k"))
print("session=" + h.SessionGet(s, "sid"))
p1 = h.QueueClaim(s, "q", 1000)
idc1 = h.QueueLastClaimId(s)
print("claim1=" + p1 + ":" + idc1)
print("again=" + h.QueueClaim(s, "q", 50) + ":" + h.QueueLastClaimId(s))
print("nack=" + h.QueueNack(s, idc1))
print("claimAfterNack=" + h.QueueClaim(s, "q", 1000))
print("ack=" + h.QueueAck(s, h.QueueLastClaimId(s)))
print("compact=" + h.StoreCompact(s))
print("stats=" + h.StoreStats(s))
print("sync=" + h.StoreSync(s))
print("close=" + h.StoreClose(s))
''')
        check(rc == 0 and "setcache=1" in out and "setsession=1" in out and
              "ids=1:2" in out and "cache=v1" in out and "session=alice" in out and
              "claim1=one:1" in out and "again=two:2" in out and "nack=1" in out and
              "claimAfterNack=one" in out and "ack=1" in out and "compact=1" in out and
              "close=1" in out and '"queue":1' in out and '"sessions":1' in out and
              '"cache":1' in out and '"compactions":1' in out,
              "WAL cache, session, queue visibility, ack/nack, sync, and compaction",
              out + err)

        import time
        time.sleep(0.15)
        rc, out, err = run_script(binary, tmp, "restart", f'''import stdlib harness as h
import stdlib system as sys
s = h.StoreOpen("{store_dir}")
if (s <= 0) {{ print("OPENERR:" + h.StoreLastError()); sys.exit(1) }}
print("cache=" + h.CacheGet(s, "k"))
print("session=" + h.SessionGet(s, "sid"))
msg = h.QueueClaim(s, "q", 1000)
print("queue=" + msg + ":" + h.QueueLastClaimId(s))
print("ack=" + h.QueueAck(s, h.QueueLastClaimId(s)))
print("empty=" + h.QueueClaim(s, "q", 1000))
print("deleteCache=" + h.CacheDelete(s, "k"))
print("deleteSession=" + h.SessionDelete(s, "sid"))
print("stats=" + h.StoreStats(s))
h.StoreClose(s)
''')
        check(rc == 0 and "cache=v1" in out and "session=alice" in out and
              "queue=two:2" in out and "ack=1" in out and "empty=\n" in out and
              "deleteCache=1" in out and "deleteSession=1" in out and '"queue":0' in out,
              "WAL restart recovers durable cache, session, and pending queue state",
              out + err)

        ttl_dir = tmp / "ttl"
        rc, out, err = run_script(binary, tmp, "ttl", f'''import stdlib harness as h
import stdlib time as tm
s = h.StoreOpen("{ttl_dir}")
print("set=" + h.CacheSet(s, "temp", "value", 40))
print("fresh=" + h.CacheGet(s, "temp"))
tm.sleep(100)
print("expired=" + h.CacheGet(s, "temp"))
print("stats=" + h.StoreStats(s))
h.StoreClose(s)
''')
        check(rc == 0 and "set=1" in out and "fresh=value" in out and
              "expired=\n" in out and '"cache":0' in out,
              "cache TTL expires bounded entries deterministically", out + err)

        torn_dir = tmp / "torn"
        rc, out, err = run_script(binary, tmp, "torn_seed", f'''import stdlib harness as h
s = h.StoreOpen("{torn_dir}")
print(h.CacheSet(s, "keep", "safe", 0))
print(h.SessionSet(s, "auth", "ok"))
h.StoreClose(s)
''')
        wal = torn_dir / "wal.log"
        original_size = wal.stat().st_size
        with wal.open("ab") as f:
            f.write(b"NVAW\x01\x00\x00")
        rc2, out2, err2 = run_script(binary, tmp, "torn_reopen", f'''import stdlib harness as h
s = h.StoreOpen("{torn_dir}")
print("cache=" + h.CacheGet(s, "keep"))
print("session=" + h.SessionGet(s, "auth"))
print("stats=" + h.StoreStats(s))
h.StoreClose(s)
''')
        check(rc == 0 and rc2 == 0 and "cache=safe" in out2 and "session=ok" in out2 and
              '"tornTail":1' in out2 and wal.stat().st_size == original_size,
              "WAL rejects and truncates torn tail while retaining committed records",
              out + out2 + err + err2)

        corrupt_dir = tmp / "corrupt"
        run_script(binary, tmp, "corrupt_seed", f'''import stdlib harness as h
s = h.StoreOpen("{corrupt_dir}")
print(h.SessionSet(s, "k", "value"))
h.StoreClose(s)
''')
        cwal = corrupt_dir / "wal.log"
        data = bytearray(cwal.read_bytes())
        data[33] ^= 0xFF
        cwal.write_bytes(data)
        rc3, out3, err3 = run_script(binary, tmp, "corrupt_open", f'''import stdlib harness as h
s = h.StoreOpen("{corrupt_dir}")
print("handle=" + s)
print("err=" + h.StoreLastError())
''')
        check(rc3 == 0 and "handle=-1" in out3 and "err=" in out3 and
              ("WAL checksum" in out3 or "WAL record" in out3),
              "WAL rejects corrupted complete records fail-closed", out3 + err3)

        denied_dir = tmp / "denied"
        rc4, out4, err4 = run_script(binary, tmp, "denied", f'''import stdlib harness as h
h.SetCapabilities(0)
s = h.StoreOpen("{denied_dir}")
print("handle=" + s)
''')
        check(rc4 != 0 and "Filesystem capability denied" in (out4 + err4),
              "WAL open fails closed without filesystem capabilities", out4 + err4)

    print("=" * 80)
    print(f"Summary: {passed}/{total} store checks passed")
    if passed == total:
        print(f"[PASS] store suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] store suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
