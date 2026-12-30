# Baremetal Standard Library (`baremetal`)

Import: `import stdlib baremetal as bm`

Zero-dependency Linux x86-64 standard library for handle-based virtual memory,
typed bounds- and alignment-checked raw region access, CPU/scheduler
introspection, kernel event file descriptors, and zero-copy I/O.

## Safety Model

- Privileged/mutating operations are gated by `CAP_FS_READ` and `CAP_FS_WRITE`.
- `PROT_WRITE | PROT_EXEC` (W^X violation) is deterministically rejected.
- All typed region reads and writes verify protection bits, bounds, and natural
  alignment before accessing memory.
- All mapped regions and file descriptors are tracked with RAII cleanup on
  process shutdown and explicit `munmap` / `closeFd` APIs.

## Virtual Memory and Typed Raw Regions

- `mmap(size, protFlags)` (`1` = read, `2` = write, `4` = exec): returns handle or `-1`.
- `munmap(handle)`: unmaps region, returns `1` or `0`.
- `mprotect(handle, protFlags)`: updates protection (W^X enforced).
- `madvise(handle, advice)` (`0` = normal, `1` = random, `2` = sequential, `3` = willneed, `4` = dontneed).
- `memfdCreate(name)`: creates anonymous in-memory fd handle.
- `regionSize(handle)`: returns mapped byte size or `-1`.
- W^X executable memory & trampolines: `mmapExec(size)` (allocates RW page ready for code emission), `protectRx(handle)` (switches to `PROT_READ | PROT_EXEC`), `protectRw(handle)` (switches back to `PROT_READ | PROT_WRITE`), `munmapExec(handle)`, and `callFn0(handle)`..`callFn4(handle, a0, a1, a2, a3)` (enforces `PROT_EXEC` and non-`PROT_WRITE` across JIT, `--eval-oracle`, and True AOT; returns `0` otherwise).
- Bulk memory: `zeroRegion(handle)`, `fillRegion(handle, offset, length, byteValue)`, `copyRegion(dstHandle, dstOffset, srcHandle, srcOffset, length)` (overlap-safe `memmove`), `writeBytes(handle, offset, data)` (returns bytes written or `-1` on invalid bounds), `readBytes(handle, offset, length)` (returns empty string on invalid bounds).
- Typed accessors: `readByte`/`writeByte`, `readI32`/`writeI32`, `readU32`/`writeU32`, `readU64`/`writeU64`, `readI64`/`writeI64`, `readF32`/`writeF32`, `readF64`/`writeF64`.

## CPU, Scheduler, and Kernel Introspection

- `pageSize()`, `cpuCount()`, `cpuCacheLine()`, `numaNodes()`
- `getAffinity()`, `setAffinity(cpuList)`, `yieldCpu()`
- `monotonicNs()`, `monotonicRawNs()`, `realtimeNs()`, `sleepNs(durationNs)`
- `getRlimit(resource)` -> `{ ok, soft, hard }`, `setRlimit(resource, soft, hard)`
- `lastErrno()`, `errnoName(code)`

## Kernel Events and Zero-Copy I/O

- `eventfd(initial, flags)`, `eventfdWrite(handle, value)`, `eventfdRead(handle)`
- `timerfd(intervalMs)`, `timerfdDrain(handle)`
- `signalfd(sigNum)`
- `epollCreate()`, `epollCtl(ep, op, fd, events)` (`1` = add, `2` = mod, `3` = del), `epollWait(ep, timeoutMs)`
- `pipePair()`, `writeFd(handle, data)`, `readFd(handle, maxBytes)`
- `sendfile(outHandle, inHandle, count)`, `splice(inHandle, outHandle, count)`
- `ftruncateFd(handle, length)`, `lseekFd(handle, offset, whence)`
- `closeFd(handle)`, `activeRegions()`, `activeFds()`

## AOT Freestanding Arena and `io_uring` Helpers (G013-G014)

When compiled with `nevaarize build` (zero-engine static Linux x86-64 ELF64):

- `arenaMark()`: returns the current bump-heap cursor address.
- `arenaReset(mark)`: restores the bump-heap cursor to `mark` in O(1) when inside the current slab (no-op when `mark == 0`).
- `ioUringSetup(entries)`: invokes Linux `SYS_io_uring_setup` (425) and returns the ring fd (or negative errno if restricted by seccomp).
- `ioUringSupported()`: probes `SYS_io_uring_setup(2)` and returns `1` if available or `0` otherwise.
