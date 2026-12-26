#!/usr/bin/env python3
"""Verify real Linux namespace, seccomp, rootfs, and cgroup sandbox boundaries."""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import time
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


def nva_string(value: str) -> str:
    return json.dumps(value, ensure_ascii=True)


def make_env(tmp: Path, cgroot: Path | None, extra: dict[str, str] | None = None) -> dict[str, str]:
    roots = tmp / "sandbox-roots"
    roots.mkdir(exist_ok=True)
    env = dict(os.environ)
    env.pop("NEVAARIZE_CAPABILITY_MASK", None)
    env.pop("NEVAARIZE_WORKER_MEMORY_BYTES", None)
    env.update({
        "NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL": "1",
        "NEVAARIZE_ORCHESTRATOR_SANDBOX": "1",
        "NEVAARIZE_ORCHESTRATOR_SANDBOX_ROOT": str(roots),
        "NVA_PARENT_SECRET": "topsecret",
    })
    if cgroot is not None:
        env["NEVAARIZE_ORCHESTRATOR_CGROUP_ROOT"] = str(cgroot)
    else:
        env.pop("NEVAARIZE_ORCHESTRATOR_CGROUP_ROOT", None)
    if extra:
        env.update(extra)
    return env


def run_nva(binary: Path, tmp: Path, name: str, source: str,
            env: dict[str, str], timeout: int = 30) -> subprocess.CompletedProcess[str]:
    script = tmp / f"{name}.nva"
    script.write_text(source, encoding="utf-8")
    return subprocess.run([str(binary), str(script)], cwd=ROOT, env=env,
                          capture_output=True, text=True, timeout=timeout)


def namespace_inodes() -> dict[str, int]:
    return {name: os.stat(f"/proc/self/ns/{name}").st_ino
            for name in ("user", "mnt", "pid", "net", "uts", "ipc", "cgroup")}


def proc_markers(marker: str) -> list[str]:
    hits: list[str] = []
    proc = Path("/proc")
    for entry in proc.iterdir():
        if not entry.name.isdigit():
            continue
        try:
            cmdline = (entry / "cmdline").read_bytes().replace(b"\0", b" ").decode("utf-8", "replace")
        except OSError:
            continue
        if marker in cmdline:
            hits.append(f"{entry.name}:{cmdline[:160]}")
    return hits


def leftovers(roots: Path, cgroot: Path) -> list[str]:
    found: list[str] = []
    if roots.is_dir():
        found.extend(f"root:{item.name}" for item in roots.iterdir())
    if cgroot.is_dir():
        found.extend(f"cgroup:{item.name}" for item in cgroot.iterdir()
                     if item.name.startswith("nva-"))
    return found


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

    with tempfile.TemporaryDirectory(prefix="nva-sandbox-linux-") as td:
        tmp = Path(td)
        cgroot = tmp / "cgroot"
        cgroot.mkdir()
        (cgroot / "cgroup.controllers").write_text("cpu memory pids\n", encoding="utf-8")
        (cgroot / "cgroup.procs").write_text("", encoding="utf-8")
        roots = tmp / "sandbox-roots"
        roots.mkdir()
        env = make_env(tmp, cgroot)

        parent_ns = namespace_inodes()
        child_code = (
            "import os,socket,ctypes,json\n"
            "libc=ctypes.CDLL(None,use_errno=True)\n"
            "r={}\n"
            "r['pid']=os.getpid()\n"
            "r['uid']=os.getuid()\n"
            "r['host']=os.uname().nodename\n"
            "r['cwd']=os.getcwd()\n"
            "r['ns']={k:os.stat('/proc/self/ns/'+k).st_ino for k in ['user','mnt','pid','net','uts','ipc','cgroup']}\n"
            "status=open('/proc/self/status').read()\n"
            "r['status']={line.split(':',1)[0]:line.split(':',1)[1].strip() for line in status.splitlines() if ':' in line}\n"
            "r['proc_numeric']=sorted(int(x) for x in os.listdir('/proc') if x.isdigit())\n"
            "r['secret']=os.environ.get('NVA_PARENT_SECRET')\n"
            "r['cap_mask']=os.environ.get('NEVAARIZE_CAPABILITY_MASK')\n"
            "r['etc_hostname']=os.path.exists('/etc/hostname')\n"
            "r['workspace']=os.path.exists('/workspace')\n"
            "r['root_home']=os.path.exists('/root')\n"
            "def try_write(path):\n"
            " try:\n"
            "  open(path,'w').write('x'); return 'ok'\n"
            " except OSError as e:\n"
            "  return e.errno\n"
            "r['escape_write']=try_write('/escape')\n"
            "r['tmp_write']=try_write('/tmp/ok')\n"
            "try:\n"
            " s=socket.socket(); r['socket']='unexpected'\n"
            "except OSError as e:\n"
            " r['socket']=e.errno\n"
            "r['ptrace']=libc.ptrace(0,0,0,0)\n"
            "r['ptrace_errno']=ctypes.get_errno()\n"
            "r['mount']=libc.mount(None,b'/tmp',b'tmpfs',0,None)\n"
            "r['mount_errno']=ctypes.get_errno()\n"
            "try:\n"
            " p=os.fork(); r['fork']='unexpected'\n"
            "except OSError as e:\n"
            " r['fork']=e.errno\n"
            "print(json.dumps(r))\n"
        )
        source = '''
import stdlib orchestrator as o
code = __CODE__
j = o.create("/usr/bin/python3", ["-c", code])
o.setCwd(j, "/tmp")
print("create=" + j)
if (j > 0) {
    print("start=" + o.start(j))
    st = o.wait(j, 10000)
    out = o.readStdout(j, -1)
    err = o.readStderr(j, -1)
    print("state=" + st["state"] + " code=" + st["exitCode"])
    print("err=" + err)
    print("json=" + out)
    o.close(j)
}
'''.replace("__CODE__", nva_string(child_code))
        result = run_nva(binary, tmp, "isolated_probe", source, env)
        out = result.stdout
        child: dict = {}
        for line in out.splitlines():
            if line.startswith("json="):
                try:
                    child = json.loads(line[5:].strip())
                except json.JSONDecodeError:
                    child = {}
        check(result.returncode == 0 and "create=1" in out and "start=1" in out
              and "state=exited code=0" in out and bool(child),
              "sandboxed child starts and reports structured probe result",
              out + result.stderr)
        check(child.get("pid") == 1 and child.get("uid") == 0
              and child.get("host") == "nevaarize-sandbox" and child.get("cwd") == "/tmp",
              "child runs as PID 1 in named UTS namespace with isolated root cwd",
              json.dumps(child)[:500])
        child_ns = child.get("ns", {})
        check(isinstance(child_ns, dict) and all(
            isinstance(child_ns.get(key), int) and child_ns[key] != value
            for key, value in parent_ns.items()),
              "user, mount, pid, net, uts, ipc, and cgroup namespaces differ from parent",
              f"parent={parent_ns} child={child_ns}")
        status = child.get("status", {})
        check(status.get("NoNewPrivs") == "1" and status.get("Seccomp") == "2"
              and status.get("Seccomp_filters") == "1" and status.get("Umask") == "0077",
              "seccomp filter, no_new_privs, and restrictive umask are active",
              json.dumps(status)[:500])
        check(child.get("proc_numeric") == [1]
              and child.get("etc_hostname") is False
              and child.get("workspace") is False
              and child.get("root_home") is False,
              "minimal rootfs and pid namespace hide host /etc, /workspace, /root, and peer PIDs",
              json.dumps(child)[:600])
        check(child.get("escape_write") == 30 and child.get("tmp_write") == "ok",
              "rootfs is read-only while tmpfs scratch remains writable",
              f"escape={child.get('escape_write')} tmp={child.get('tmp_write')}")
        check(child.get("socket") == 1 and child.get("ptrace") == -1
              and child.get("ptrace_errno") == 1 and child.get("mount") == -1
              and child.get("mount_errno") == 1 and child.get("fork") == 1,
              "seccomp denies socket, ptrace, mount, and fork with EPERM",
              json.dumps(child)[:500])
        check(child.get("secret") is None and child.get("cap_mask") == "15",
              "sandbox child receives scrubbed environment and effective capability mask",
              f"secret={child.get('secret')!r} cap_mask={child.get('cap_mask')!r}")

        # Live fixture cgroup directory created during the job and removed after close.
        long_code = "import time; print('cgroup-child'); time.sleep(1.5)"
        cgroup_source = '''
import stdlib orchestrator as o
import stdlib time as tm
code = __CODE__
j = o.create("/usr/bin/python3", ["-c", code])
print("create=" + j)
print("start=" + o.start(j))
tm.sleep(500)
print("wait=" + o.wait(j, 5000)["state"])
print("close=" + o.close(j))
'''.replace("__CODE__", nva_string(long_code))
        (tmp / "cgroup_probe.nva").write_text(cgroup_source, encoding="utf-8")
        proc = subprocess.Popen([str(binary), str(tmp / "cgroup_probe.nva")], cwd=ROOT,
                                env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        cgroup_dir: Path | None = None
        deadline = time.monotonic() + 3.0
        while time.monotonic() < deadline:
            candidates = sorted(cgroot.glob("nva-*"))
            if candidates:
                cgroup_dir = candidates[0]
                break
            time.sleep(0.02)
        cgroup_details = ""
        cgroup_ok = False
        if cgroup_dir is not None and cgroup_dir.is_dir():
            try:
                memory = (cgroup_dir / "memory.max").read_text(encoding="utf-8").strip()
                cpu = (cgroup_dir / "cpu.max").read_text(encoding="utf-8").strip()
                pids = (cgroup_dir / "pids.max").read_text(encoding="utf-8").strip()
                procs = (cgroup_dir / "cgroup.procs").read_text(encoding="utf-8").strip()
                cgroup_ok = (memory.isdigit() and int(memory) > 0
                             and re.fullmatch(r"[0-9]+ 100000", cpu) is not None
                             and pids.isdigit() and int(pids) > 0
                             and procs.isdigit() and int(procs) > 0)
                cgroup_details = f"memory={memory} cpu={cpu} pids={pids} procs={procs}"
            except OSError as exc:
                cgroup_details = str(exc)
        out, err = proc.communicate(timeout=10)
        check(proc.returncode == 0 and cgroup_ok and "wait=exited" in out and "close=1" in out,
              "delegated cgroup v2 fixtures receive memory, cpu, pids limits and child attachment",
              cgroup_details + " " + out + err)
        check(not leftovers(roots, cgroot),
              "sandbox root and cgroup directories are removed after job completion",
              str(leftovers(roots, cgroot)))

        # Timeout cleanup and no surviving orphan process.
        marker = "nva-sandbox-orphan-marker"
        orphan_code = f"import time; print('{marker}'); time.sleep(30)"
        orphan_source = '''
import stdlib orchestrator as o
code = __CODE__
j = o.create("/usr/bin/python3", ["-c", code])
o.setTimeout(j, 500)
print("start=" + o.start(j))
st = o.wait(j, 5000)
print("state=" + st["state"] + " code=" + st["exitCode"] + " timedOut=" + st["timedOut"])
print("close=" + o.close(j))
'''.replace("__CODE__", nva_string(orphan_code))
        killed = run_nva(binary, tmp, "orphan_probe", orphan_source, env)
        orphan_hits = proc_markers(marker)
        check(killed.returncode == 0 and "state=timedout code=137 timedOut=1" in killed.stdout
              and "close=1" in killed.stdout and not orphan_hits and not leftovers(roots, cgroot),
              "timeout kills sandboxed child process tree and removes all residue",
              killed.stdout + killed.stderr + " hits=" + str(orphan_hits[:2]))

        # Memory limit is inherited by sandboxed grandchildren.
        memory_code = (
            "try:\n"
            " a=bytearray(512*1024*1024)\n"
            " print('allocated')\n"
            "except MemoryError:\n"
            " print('memory-denied')\n"
        )
        memory_source = '''
import stdlib orchestrator as o
code = __CODE__
j = o.create("/usr/bin/python3", ["-c", code])
o.start(j)
o.wait(j, 5000)
print("out=" + o.readStdout(j, -1))
print("err=" + o.readStderr(j, -1))
o.close(j)
'''.replace("__CODE__", nva_string(memory_code))
        memory_env = make_env(tmp, cgroot, {"NEVAARIZE_WORKER_MEMORY_BYTES": str(64 * 1024 * 1024)})
        memory_run = run_nva(binary, tmp, "memory_probe", memory_source, memory_env)
        check(memory_run.returncode == 0 and "memory-denied" in memory_run.stdout
              and "allocated" not in memory_run.stdout,
              "sandboxed child inherits bounded RLIMIT_AS memory ceiling",
              memory_run.stdout + memory_run.stderr)

        # Harness worker path uses the same sandbox boundary.
        worker_script = tmp / "sandbox_worker.nva"
        worker_script.write_text('print("WORKER_SANDBOX_OK")\n', encoding="utf-8")
        worker_source = '''
import stdlib harness as h
res = h.runWorker(__SCRIPT__, "", 5000)
print("rc=" + res["exitCode"])
print("out=" + res["stdout"])
print("err=" + res["stderr"])
'''.replace("__SCRIPT__", nva_string(str(worker_script)))
        worker_run = run_nva(binary, tmp, "worker_probe", worker_source, env)
        check(worker_run.returncode == 0 and "rc=0" in worker_run.stdout
              and "WORKER_SANDBOX_OK" in worker_run.stdout and not leftovers(roots, cgroot),
              "harness worker child executes inside the sandbox and cleans up",
              worker_run.stdout + worker_run.stderr)

        # Invalid cgroup configuration must fail closed at start.
        bad_source = '''
import stdlib orchestrator as o
j = o.create("/bin/sh", ["-c", "printf x"])
print("create=" + j)
print("start=" + o.start(j))
o.close(j)
'''
        bad_env = make_env(tmp, None, {
            "NEVAARIZE_ORCHESTRATOR_CGROUP_ROOT": str(tmp / "missing-cgroup-root"),
        })
        bad_run = run_nva(binary, tmp, "bad_cgroup", bad_source, bad_env)
        check(bad_run.returncode == 0 and "create=1" in bad_run.stdout
              and "start=0" in bad_run.stdout and not leftovers(roots, cgroot),
              "invalid delegated cgroup root fails closed before spawning",
              bad_run.stdout + bad_run.stderr)

        # Explicit allow-external boundary is preserved with sandbox mode active.
        boundary_source = '''
import stdlib orchestrator as o
print("handle=" + o.create("/bin/sh", ["-c", "printf x"]))
'''
        boundary_env = make_env(tmp, cgroot)
        boundary_env.pop("NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL", None)
        boundary_run = run_nva(binary, tmp, "external_boundary", boundary_source, boundary_env)
        check(boundary_run.returncode == 0 and "handle=-1" in boundary_run.stdout,
              "external executable opt-in remains enforced when sandbox mode is enabled",
              boundary_run.stdout + boundary_run.stderr)

        security = (ROOT / "docs" / "SECURITY.md").read_text(encoding="utf-8").lower()
        orch_doc = (ROOT / "docs" / "stdlib" / "orchestrator.md").read_text(encoding="utf-8").lower()
        backend = (ROOT / "docs" / "internals" / "backend-guide.md").read_text(encoding="utf-8").lower()
        docs_ok = all(token in security for token in ("seccomp", "cgroup v2", "namespace", "pivot_root")) \
            and "nevaarize_orchestrator_sandbox" in orch_doc and "seccomp" in orch_doc \
            and "seccomp" in backend and "cgroup v2" in backend
        check(docs_ok, "security, orchestrator, and backend documentation describe the sandbox contract",
              "missing sandbox documentation markers")

    print("=" * 80)
    print(f"Summary: {passed}/{total} Linux sandbox checks passed")
    if passed == total:
        print(f"[PASS] Linux sandbox suite: {passed}/{total} checks passed")
        return 0
    print(f"[FAIL] Linux sandbox suite: {total - passed}/{total} checks failed")
    return 1


if __name__ == "__main__":
    sys.exit(main())
