# Standard Library: `async`

The `async` module provides helper operations for Nevaarize task handles produced by `async function` declarations. Async functions execute on the shared worker thread pool and return a task handle immediately; `await` consumes the result or re-throws a worker exception.

```nva
import stdlib async as a
```

Task handles are value type tag `10`. Arguments and results crossing worker boundaries are cloned with cycle-safe container cloning across thread-local GC arenas. Task execution respects `NEVAARIZE_MAX_ASYNC_QUEUE` and call/stack depth limits. When the environment variable is unset, the smart default derives a finite queue cap (`64..4096`) from realtime memory headroom; explicit `0` keeps the unlimited legacy meaning and `NEVAARIZE_SMART_LIMITS=0` restores legacy defaults.

## Function Reference

- `spawn(callable, args...)`: Submits a callable task and returns a task handle in the JIT runtime path.
- `await(task)`: Waits for task completion, returns the task result, and re-throws worker exceptions in the awaiting frame. Awaiting a task releases its registry entry.
- `status(task)`: Returns `"pending"` while running, `"ready"` when complete, or `"invalid"` for an unknown or released task handle.
- `isTask(value)`: Returns `1` when the value is a live task handle, otherwise `0`.
- `free(task)`: Releases a task registry entry without awaiting it, useful for fire-and-forget tasks created in loops. Freeing an already released or invalid handle is a safe no-op.

## Task Lifecycle

- Calling an `async function` queues work on the worker thread pool and returns a task handle.
- `await task` waits for completion, unpacks the return value, and releases the task entry.
- Worker exceptions are captured and re-thrown when awaited, so `try / catch` in the parent handles them normally.
- Call `async.free(task)` when a task will not be awaited so registry entries are reclaimed deterministically.
- Handle ownership is per task: once awaited or freed, `isTask(task)` reports `0` and `status(task)` reports `"invalid"`.

## Resource and Error Notes

- `NEVAARIZE_MAX_ASYNC_QUEUE` caps queued tasks and applies backpressure. The smart dynamic default is finite, explicit `0` disables the cap, and explicit nonzero values override it exactly.
- OOM while cloning async arguments or receiving results raises a catchable runtime error.
- Parameter and result cloning preserves cyclic arrays, maps, and structs (see `tests/adequacy/positive/08-async-gc-cycles.nva`).

## Example

```nva
import stdlib async as a

async function addOne(value) {
    return value + 1
}

task = addOne(41)
print("status before await:", a.status(task))
print("isTask:", a.isTask(task))
result = await task
print("result:", result)
print("isTask after await:", a.isTask(task))

for (i in Range(0, 4)) {
    pending = addOne(i)
    a.free(pending)
}
```
