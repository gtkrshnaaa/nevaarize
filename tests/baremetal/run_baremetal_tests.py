#!/usr/bin/env python3
"""G008 Linux x86-64 baremetal stdlib verification suite."""

import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "bin" / "nevaarize"

CASES = {
    "vm_and_typed_regions": """
import stdlib baremetal as bm

function main(): void {
    ps = bm.pageSize()
    print(ps >= 4096)
    // W^X violation (PROT_READ=1 | PROT_WRITE=2 | PROT_EXEC=4 = 7) must fail closed
    wxBad = bm.mmap(ps, 7)
    print(wxBad == -1)

    h = bm.mmap(ps, 3)
    print(h > 0)
    print(bm.regionSize(h) == ps)
    print(bm.writeByte(h, 0, 202))
    print(bm.readByte(h, 0))
    print(bm.writeI32(h, 4, -12345))
    print(bm.readI32(h, 4))
    // Misaligned i32 write must fail closed
    print(bm.writeI32(h, 5, 99))
    print(bm.writeU32(h, 8, 4000000000))
    print(bm.readU32(h, 8))
    print(bm.writeU64(h, 16, 1234567890123))
    print(bm.readU64(h, 16))
    print(bm.writeF32(h, 24, 3.5))
    print(bm.readF32(h, 24))
    // Out-of-bounds write must fail closed
    print(bm.writeU64(h, ps, 1))
    // madvise MADV_NORMAL (0)
    print(bm.madvise(h, 0))
    // Switch to read-only (PROT_READ=1): write must fail, read succeeds
    print(bm.mprotect(h, 1))
    print(bm.writeByte(h, 0, 1))
    print(bm.readByte(h, 0))
    // memfd create + close
    mfd = bm.memfdCreate("g008test")
    print(mfd > 0)
    print(bm.closeFd(mfd))
    print(bm.munmap(h))
    print(bm.activeRegions() == 0)
    print(bm.activeFds() == 0)
}

main()
""",
    "cpu_clock_and_rlimit": """
import stdlib baremetal as bm

function main(): void {
    print(bm.cpuCount() >= 1)
    print(bm.numaNodes() >= 1)
    aff = bm.getAffinity()
    print(len(aff) >= 1)
    print(bm.setAffinity([aff[0]]))
    t1 = bm.monotonicNs()
    t2 = bm.monotonicNs()
    print(t1 > 0)
    print(t2 >= t1)
    r1 = bm.monotonicRawNs()
    print(r1 > 0)
    rl = bm.getRlimit(7)
    print(rl["ok"])
    print(rl["soft"] != 0)
}

main()
""",
    "kernel_events_and_zero_copy": """
import stdlib baremetal as bm

function main(): void {
    efd = bm.eventfd(0, 0)
    ep = bm.epollCreate()
    print(efd > 0)
    print(ep > 0)
    // EPOLL_CTL_ADD=1, EPOLLIN=1
    print(bm.epollCtl(ep, 1, efd, 1))
    print(bm.eventfdWrite(efd, 5))
    ready = bm.epollWait(ep, 100)
    print(len(ready))
    print(ready[0] == efd)
    print(bm.eventfdRead(efd))
    print(bm.closeFd(ep))
    print(bm.closeFd(efd))

    tfd = bm.timerfd(10)
    print(tfd > 0)
    print(bm.timerfdDrain(tfd) >= 0)
    print(bm.closeFd(tfd))

    sfd = bm.signalfd(10)
    print(sfd > 0)
    print(bm.closeFd(sfd))

    p1 = bm.pipePair()
    p2 = bm.pipePair()
    print(len(p1) == 2)
    print(len(p2) == 2)
    print(bm.writeFd(p1[1], "zeroCopyPayload"))
    moved = bm.splice(p1[0], p2[1], 15)
    print(moved)
    print(bm.readFd(p2[0], 64))
    bm.closeFd(p1[0])
    bm.closeFd(p1[1])
    bm.closeFd(p2[0])
    bm.closeFd(p2[1])
    print(bm.activeFds() == 0)
}

main()
""",
    "bulk_memory_clock_and_sendfile": """
import stdlib baremetal as bm

function main(): void {
    ps = bm.pageSize()
    h = bm.mmap(ps, 3)
    print(bm.zeroRegion(h))
    print(bm.fillRegion(h, 0, 16, 65))
    print(bm.readBytes(h, 0, 4))
    print(bm.writeBytes(h, 32, "wireProto"))
    print(bm.copyRegion(h, 64, h, 32, 9))
    print(bm.readBytes(h, 64, 9))
    print(bm.writeI64(h, 128, -987654321012))
    print(bm.readI64(h, 128))
    print(bm.writeF64(h, 136, 3.1415926535))
    print(bm.readF64(h, 136) > 3.14)
    print(bm.munmap(h))

    print(bm.cpuCacheLine() >= 16)
    print(bm.yieldCpu())
    print(bm.realtimeNs() > 0)
    print(bm.sleepNs(1000000))
    print(bm.errnoName(0))
    print(bm.lastErrno() >= 0)

    mfd = bm.memfdCreate("sfTest")
    p = bm.pipePair()
    print(bm.ftruncateFd(mfd, 16))
    print(bm.writeFd(mfd, "helloZeroCopy!"))
    print(bm.lseekFd(mfd, 0, 0))
    sent = bm.sendfile(p[1], mfd, 14)
    print(sent)
    print(bm.readFd(p[0], 32))
    bm.closeFd(mfd)
    bm.closeFd(p[0])
    bm.closeFd(p[1])
    print(bm.activeRegions() == 0)
    print(bm.activeFds() == 0)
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
    with tempfile.TemporaryDirectory(prefix="nva_g008_tests_") as td:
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

    print(f"\n[SUMMARY] G008 baremetal suite: {passed}/{total}")
    return 0 if passed == total else 1


if __name__ == "__main__":
    raise SystemExit(main())
