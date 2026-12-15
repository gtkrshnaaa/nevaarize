# Standard Library: `sync`

The `sync` module provides mutexes, semaphores, bounded or unbounded integer channels, cancellation tokens, and atomic integer cells for coordinated async work.

```nva
import stdlib sync as syn
```

## Mutexes and Semaphores

- `mutexCreate()`: Returns a mutex handle or `-1`.
- `mutexLock(handle)` / `mutexUnlock(handle)`: Lock or unlock a mutex.
- `mutexIsLocked(handle)`: Returns `1` while held, otherwise `0`.
- `mutexFree(handle)`: Releases the handle registry entry.
- `semCreate(initial)`: Creates a counting semaphore with an initial count.
- `semWait(handle)` / `semPost(handle)` / `semFree(handle)`: Wait, signal, and release a semaphore.

## Channels

- `channelCreate(capacity)`: Creates an integer channel. A capacity of `0` means unbounded; positive capacity applies backpressure.
- `channelSend(handle, value)`: Sends an integer, blocking when a bounded channel is full. Returns `1` or `0` if closed.
- `channelRecv(handle)`: Blocks until a value is available or the channel closes.
- `channelTryRecv(handle)`: Returns the next value without blocking, or `-1` when empty.
- `channelClose(handle)`: Wakes all waiters and closes the channel.
- `channelFree(handle)`: Closes and removes the channel.
- `channelSize(handle)`: Returns the number of queued values.

## Cancellation and Atomics

- `cancelCreate()`, `cancel(handle)`, `isCancelled(handle)` / `isset(handle)`, `cancelFree(handle)`: Cooperative cancellation token.
- `atomicCreate(initial)`, `atomicAdd(handle, delta)`, `atomicGet(handle)`, `atomicSet(handle, value)`, `atomicCas(handle, expected, desired)`: Lock-free 64-bit integer atomic operations.

## Example

```nva
import stdlib sync as syn

counter = syn.atomicCreate(0)
async function bump(handle, iterations) {
    i = 0
    while (i < iterations) {
        syn.atomicAdd(handle, 1)
        i = i + 1
    }
    return 1
}
t1 = bump(counter, 100)
t2 = bump(counter, 100)
r1 = await t1
r2 = await t2
print(syn.atomicGet(counter))
```
