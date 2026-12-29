# Standard Library: `orchestrator`

The `orchestrator` module provides Linux x86-64 native process and job supervision for long-running services, worker pools, and coordinated subprocess trees. It uses dependency-free POSIX/Linux primitives (`fork`, `execve`, `setpgid`, `pipe2`, `poll`, `kill`, `waitpid`) and integrates with existing Nevaarize capability and cancellation primitives.

```nva
import stdlib orchestrator as orch
```

## Capabilities and Security

Process spawning derives from the monotonic capability mask managed by `harness.setCapabilities(mask)` and `NEVAARIZE_CAPABILITY_MASK`:

- `create` and `start` require filesystem read (`1`) and write (`2`) bits.
- `setCwd` requires filesystem read (`1`).
- `setEnv` requires environment (`8`).
- `setCapabilities(handle, mask)` assigns an unstarted job a child capability mask. The effective mask is `mask & parentMask`; parent bits cannot be granted to a child, and the child cannot raise its inherited mask.
- By default `create` accepts only the current Nevaarize executable (`/proc/self/exe` or an equivalent path) so untrusted job paths stay inside the Nevaarize runtime capability gate. Launching any other external executable requires the explicit `NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL=1` opt-in. This opt-in is unsandboxed: external binaries ignore Nevaarize capability masks and retain the parent UID and OS permissions.

Denied capabilities return `-1` from `create` or `0` from configuration/start methods without spawning a child. Child environments are scrubbed: only `PATH`, `LANG`, `LC_ALL`, `LC_CTYPE`, `TZ`, explicit job overrides, and the effective `NEVAARIZE_CAPABILITY_MASK` are passed. Parent secrets are not inherited unless explicitly set for the job, and `NEVAARIZE_CAPABILITY_MASK` is reserved. Child startup applies `PR_SET_NO_NEW_PRIVS`, disables dumpability, sets `umask 077`, zeroes core dumps, applies bounded `RLIMIT_NOFILE`, `RLIMIT_FSIZE`, `RLIMIT_CPU`, `RLIMIT_AS`, and `RLIMIT_NPROC`, closes extra file descriptors, and runs in its own process group. Children still run with the same user and permissions as the parent process. The module does not create namespaces, change UIDs, or provide filesystem chroot isolation; use capability reduction, outer systemd or container boundaries, cgroups v2, Linux namespaces, and least-privilege OS users when untrusted workloads are involved. Child stdin is connected to `/dev/null`.


## Linux OS Sandbox Mode

Set `NEVAARIZE_ORCHESTRATOR_SANDBOX=1` to require the Linux OS sandbox for every orchestrated child process, including `harness.runWorker` children. The sandbox is fail-closed: if namespace, mount, root filesystem, seccomp, or configured cgroup setup fails, the child exits with status `126` and never executes the requested program.

- The child creates new mount, network, UTS, IPC, cgroup, PID, and user namespaces. It becomes PID 1 in the new PID namespace, sets host name `nevaarize-sandbox`, mounts a private `/proc`, and maps a single root UID/GID inside the user namespace.
- A minimal root filesystem is assembled in a private mount namespace, pivoted with `pivot_root` (`SYS_pivot_root`), and the old root is detached. Host `/usr` is bind-mounted read-only, `/bin`, `/lib`, `/lib64`, and `/sbin` are read-only symlinks to `/usr`, and only `ld.so.cache` and `ld.so.conf` are exposed read-only from `/etc`. `/tmp` is a bounded tmpfs scratch mount; the root filesystem is remounted read-only before execution. Host `/etc/hostname`, `/workspace`, `/root`, and credential paths are never mounted.
- A static seccomp-BPF filter denies network sockets, `ptrace`, `process_vm_*`, `mount`, `umount2`, `pivot_root`, `chroot`, `unshare`, `setns`, `clone`/`clone3`, `fork`/`vfork`, credential changes, keyrings, kernel module loading, `kexec`, `reboot`, swap, `bpf`, `perf_event_open`, `userfaultfd`, `io_uring_setup`, `open_by_handle_at`, `syslog`, `acct`, `quotactl`, and fanotify with `EPERM`. Attempts to write outside `/tmp`, open sockets, fork, ptrace, or mount fail closed.
- Set `NEVAARIZE_ORCHESTRATOR_CGROUP_ROOT` to a delegated cgroup v2 directory. Each job gets a child cgroup with `memory.max` from `NEVAARIZE_WORKER_MEMORY_BYTES`, `cpu.max` from the active CPU budget, `pids.max` from `NEVAARIZE_WORKER_MAX_PROCESSES`, and the child PID written into `cgroup.procs`; cleanup writes `cgroup.kill` and removes the child cgroup. An invalid configured root fails start before spawning.
- `NEVAARIZE_ORCHESTRATOR_SANDBOX_ROOT` selects the temporary base directory used for rootfs staging (default `/tmp`). The parent removes staging directories and cgroups after every exit, timeout, cancellation, or close.
- The sandbox mode still requires `NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL=1` for external executables. Its runtime capability mask, environment scrubbing, stdio capture, timeout, cancellation, and signal contracts remain unchanged. Script paths for self-executed Nevaarize children are bind-mounted read-only into the sandbox at their original absolute path so inputs are visible without exposing the rest of the host filesystem.

## Job Lifecycle

Jobs use integer handles allocated in creation order. A job starts in `created`, transitions to `running` on `start`, and finishes in `exited`, `signaled`, `timedout`, or `cancelled`. Child stdout and stderr pipes remain blocking for the child so external programs and Nevaarize workers never receive unexpected `EAGAIN` on normal writes. The parent drains descriptors nonblocking and `wait`, `status`, and `cancel` pump active peer jobs so a full pipe on one job cannot starve another. Calling `status`, `wait`, `cancel`, `readStdout`, `readStderr`, or `close` pumps child pipes, checks expiration, applies bound cancellation tokens, and reaps exited children. No background polling thread is created.

### `orch.create(program, args)`

Creates an unstarted job descriptor. `program` is a non-empty executable name or path; `args` is an array of string arguments. Embedded NUL bytes are rejected. Returns a positive handle or `-1` when capability, job cap, handle cap, or argument validation fails.

### `orch.setCwd(handle, path)`

Sets the child working directory before `start`. Returns `1` on success or `0` when the job is not in `created`, the path is empty, exceeds 4096 bytes, contains NUL, or filesystem read capability is missing.

### `orch.setEnv(handle, name, value)`

Adds or replaces one environment variable for the child before `start`. The child receives the scrubbed allowlist environment plus explicit job overrides. `NEVAARIZE_CAPABILITY_MASK` is reserved and rejected. Names must be non-empty, at most 256 bytes, and contain neither `=` nor NUL; values are limited to 65536 bytes and must not contain NUL. Up to 256 overrides are allowed per job. Requires environment capability. Returns `1` or `0`.

### `orch.setCapabilities(handle, mask)`

Configures the child capability mask for an unstarted job. The effective mask is intersected with the parent capability mask; bits unavailable to the parent are never granted. Returns the effective child mask on success or `-1` for an invalid handle, non-created job, or negative mask. The child receives this value through `NEVAARIZE_CAPABILITY_MASK` and runtime capability reduction is monotonic.

### `orch.setTimeout(handle, timeoutMs)`

Sets the job execution timeout before `start`. `0` disables the timeout. Negative values are rejected; positive values are clamped to 24 hours. When the deadline expires while running, the entire process group receives `SIGKILL`, the job is reaped, and terminal state becomes `timedout` with `timedOut = true` and `exitCode = 137`. Returns `1` or `0`.

### `orch.setMaxOutputBytes(handle, maxBytes)`

Sets the per-stream stdout and stderr capture bound before `start`. Non-positive values are rejected. Values larger than the runtime policy ceiling are clamped to that ceiling. Captured bytes beyond the bound are drained from the pipe and discarded so the child cannot block on a full pipe; the job sets `outputTruncated = true` and accounts discarded bytes in `outputDroppedBytes`. Returns `1` or `0`.

### `orch.setCancelToken(handle, tokenHandle)`

Binds a cancellation token created by `sync.cancelCreate()` to an unfinished job. Binding may happen before `start` or while the job is running. Passing `0` clears the binding; negative values return `0`. When `status`, `wait`, `cancel`, `readStdout`, or `readStderr` observes a triggered token, the job starts graceful cancellation using the runtime shutdown grace. If the token is already set before `start`, `start` refuses to spawn, marks the job `cancelled`, and returns `0`. Returns `1` or `0`.

### `orch.start(handle)`

Starts a created job. The child receives blocking stdout and stderr pipes, the scrubbed environment plus explicit overrides, configured working directory, effective capability mask, `PR_SET_NO_NEW_PRIVS`, disabled dumpability, `umask 077`, zero core dump limit, bounded rlimits, closed extra descriptors, its own process group, stdin connected to `/dev/null`, and nonblocking parent-side output readers. Executable lookup uses the child's effective `PATH` override or the parent `PATH` when the program contains no slash. External programs require `NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL=1` and remain unsandboxed by capability masks. Missing or non-executable programs exit with code `127`; working-directory or stdio setup failure exits with code `126`. Returns `1` on success or `0` on invalid state, denied capability, already cancelled token, or pipe/fork failure.

### `orch.status(handle)`

Returns the current status map after pumping output, reaping, timeout enforcement, and cancel-token checks. An unknown or closed handle returns a map with `state = "invalid"`, `finished = true`, `exitCode = -1`, and `error = "invalid handle"`.

### `orch.wait(handle, timeoutMs)`

Pumps active peer jobs and waits for the target job to finish. `timeoutMs = 0` performs one immediate pump and returns the current status map; negative values wait indefinitely; positive values bound only the wait call and return `running` if the deadline passes without killing the child. Job execution timeouts are controlled by `setTimeout`. Returns the status map.

### `orch.readStdout(handle, maxBytes)` / `orch.readStderr(handle, maxBytes)`

Pumps the job and drains queued captured output. `maxBytes < 0` returns and clears all buffered bytes, `0` returns an empty string without draining, and a positive value returns up to that many bytes from the front of the stream. Unknown handles return an empty string. Streaming while running is supported by alternating `wait` with short timeouts and `readStdout`/`readStderr`.

### `orch.writeStdin(handle, data)` / `orch.closeStdin(handle)`

`writeStdin(handle, data)` writes bytes non-blockingly to the running child's stdin pipe and returns the number of bytes written (or `-1` on closed/invalid/broken pipe). `closeStdin(handle)` closes the child's stdin pipe to send EOF and returns `1` or `0`.

### `orch.signal(handle, signalNumber)`

Sends a valid Linux signal number (`1..64`) to a running job's process group, falling back to the direct child PID if group signaling reports no target. Returns `1` if the signal was delivered or `0` for invalid handles, non-running jobs, or invalid signal numbers. Direct signals do not mark a job cancelled; a signal-terminated process reports `state = "signaled"` with the numeric signal and `exitCode = 128 + signal`.

### `orch.cancel(handle, graceMs)`

Requests graceful shutdown. For a created job, marks it `cancelled`, `finished = true`, and returns the status map immediately. For a running job, sends `SIGTERM` to the process group, marks `cancelled = true`, waits up to `graceMs` while pumping output and reaping, and escalates to process-group `SIGKILL` if the job is still running at the deadline. Negative `graceMs` selects the runtime shutdown grace policy; `0` escalates immediately after the initial reap check. Terminal state is `cancelled`, with `exitCode` reflecting the observed exit or `137` when forced. Invalid handles return an `invalid` status map.

### `orch.close(handle)`

Releases a job handle. Finished jobs are removed immediately. Running jobs receive process-group `SIGKILL`, are reaped, and have pipes closed before removal. Returns `1` when the handle existed and `0` for unknown or already closed handles. Handles must be closed to release registry entries; finished handles remain open and countable until closed.

### `orch.activeCount()`

Returns the number of open handles whose state is not finished (`created` or `running`).

### `orch.health()`

Returns the runtime health map:

| Key | Type | Meaning |
|:---|:---|:---|
| `healthy` | `bool` | Runtime configuration invariant status |
| `activeJobs` | `int` | Open created or running job handles |
| `runningJobs` | `int` | Open handles currently in `running` |
| `openJobs` | `int` | Total open handles in the registry |
| `maxJobs` | `int` | Active runtime open-job policy limit (`0` unlimited) |
| `maxOutputBytes` | `int` | Per-stream output policy ceiling |
| `defaultTimeoutMs` | `int` | Default per-job timeout policy |
| `shutdownGraceMs` | `int` | Default graceful cancel grace policy |
| `totalStarted` | `int` | Jobs spawned since runtime initialization |
| `totalFinished` | `int` | Jobs that reached a terminal state |
| `totalTimedOut` | `int` | Jobs terminated by execution timeout |
| `totalCancelled` | `int` | Jobs marked cancelled, including created jobs cancelled before start |
| `droppedOutputBytes` | `int` | Aggregate output bytes discarded by capture bounds |

## Status Map

`status`, `wait`, and `cancel` return maps with the following keys:

| Key | Type | Meaning |
|:---|:---|:---|
| `handle` | `int` | Job handle |
| `state` | `string` | `created`, `running`, `exited`, `signaled`, `timedout`, `cancelled`, or `invalid` |
| `finished` | `bool` | Terminal state reached |
| `running` | `bool` | State is currently `running` |
| `pid` | `int` | Child PID or `0` before start |
| `exitCode` | `int` | Exit code, `128 + signal`, `137` on timeout, or `-1` when unavailable |
| `signal` | `int` | Terminating signal number or `0` |
| `timedOut` | `bool` | Execution timeout triggered |
| `cancelled` | `bool` | Cancellation requested or applied |
| `outputTruncated` | `bool` | At least one output stream dropped bytes |
| `outputDroppedBytes` | `int` | Bytes dropped from both streams |
| `stdoutBytes` | `int` | Raw stdout bytes consumed from the pipe |
| `stderrBytes` | `int` | Raw stderr bytes consumed from the pipe |
| `stdoutBuffered` | `int` | Stdout bytes queued for reading |
| `stderrBuffered` | `int` | Stderr bytes queued for reading |
| `elapsedMs` | `int` | Monotonic elapsed lifetime in milliseconds |
| `error` | `string` | Stable error description for invalid handles, otherwise empty |

## Resource Policy

Job caps derive from the shared realtime resource budget, so CPU pressure can tighten admission while respecting explicit environment overrides. `NEVAARIZE_MAX_HANDLES` also applies to open orchestrator jobs.

| Variable | Purpose | Default |
|:---|:---|:---|
| `NEVAARIZE_ORCHESTRATOR_MAX_JOBS` | Maximum open job handles (`0` unlimited except handle cap) | derived `8..256` from CPU budget |
| `NEVAARIZE_ORCHESTRATOR_ALLOW_EXTERNAL` | Explicit opt-in for unsandboxed external executables outside the Nevaarize self executable; `1` allows, any other value denies | Disabled (`0`) |
| `NEVAARIZE_ORCHESTRATOR_MAX_OUTPUT_BYTES` | Per-stream captured output ceiling; non-positive restores default | `1048576` |
| `NEVAARIZE_ORCHESTRATOR_DEFAULT_TIMEOUT_MS` | Default per-job execution timeout (`0` disabled, negative treated as `0`) | `0` |
| `NEVAARIZE_ORCHESTRATOR_SHUTDOWN_GRACE_MS` | Default cancel grace before `SIGKILL`; negative restores default | `1000` |
| `NEVAARIZE_WORKER_MEMORY_BYTES` | Child `RLIMIT_AS` memory ceiling; `0` disables | derived `64 MiB..4 GiB` |
| `NEVAARIZE_WORKER_NOFILE` | Child `RLIMIT_NOFILE` descriptor ceiling | `256` |
| `NEVAARIZE_WORKER_FSIZE_BYTES` | Child `RLIMIT_FSIZE` file-size ceiling | `67108864` |
| `NEVAARIZE_WORKER_MAX_PROCESSES` | Child `RLIMIT_NPROC` process ceiling | `256` |

## Example

```nva
import stdlib orchestrator as orch
import stdlib lock as syn

token = syn.cancelCreate()
job = orch.create("/bin/sh", ["-c", "printf ready; sleep 30"])
orch.setCwd(job, "/tmp")
orch.setEnv(job, "SERVICE_MODE", "worker")
orch.setTimeout(job, 10000)
orch.setMaxOutputBytes(job, 4096)
orch.setCancelToken(job, token)
orch.start(job)

ready = orch.wait(job, 20)
print("pid", ready["pid"], "state", ready["state"])

// Graceful cancellation through the bound sync token.
syn.cancel(token)
final = orch.wait(job, 2000)
print("state", final["state"], "cancelled", final["cancelled"])
print("output", orch.readStdout(job, -1))
print("health", orch.health()["healthy"])
orch.close(job)
syn.cancelFree(token)
```
