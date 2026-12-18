# Standard Library: `sync`

The `sync` module provides mutexes, read-write locks, wait groups, semaphores, bounded or unbounded integer channels, cancellation tokens, and atomic integer cells for coordinated async work.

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

## Read-Write Locks

- `rwlockCreate()`: Returns a read-write lock handle or `-1`.
- `rwlockLockRead(handle)` / `rwlockUnlockRead(handle)`: Acquire or release a shared reader lock. Multiple readers may hold the lock concurrently; unlocking an unlocked reader returns `0`.
- `rwlockLockWrite(handle)` / `rwlockUnlockWrite(handle)`: Acquire or release an exclusive writer lock. Writers exclude readers and other writers; unlocking an unlocked writer returns `0`.
- `rwlockIsLocked(handle)`: Returns `1` while any reader or writer holds the lock, otherwise `0`.
- `rwlockFree(handle)`: Releases an unlocked handle registry entry; returns `0` while locked or for invalid handles.

## Wait Groups

- `waitGroupCreate()`: Returns a wait-group handle or `-1`.
- `waitGroupAdd(handle, delta)`: Adjusts the pending count. Negative values cannot reduce below zero, positive values guard overflow, and zero wakes all waiters.
- `waitGroupDone(handle)`: Decrements the pending count by one; returns `0` for invalid handles, closed groups, or count zero.
- `waitGroupWait(handle)`: Blocks until the pending count reaches zero and returns `1`, or returns `0` if the group is freed/closed while waiting or handles are invalid.
- `waitGroupCount(handle)`: Returns the current pending count or `-1` for an invalid handle.
- `waitGroupFree(handle)`: Wakes blocked waiters, releases the handle, and returns `1`; waiting on a freed handle returns `0`.
- All handle-based sync managers share `NEVAARIZE_MAX_HANDLES`; invalid or closed handles fail closed with the return values above.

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
group = syn.waitGroupCreate()
syn.waitGroupAdd(group, 2)
async function bump(handle, iterations, groupHandle) {
    i = 0
    while (i < iterations) {
        syn.atomicAdd(handle, 1)
        i = i + 1
    }
    syn.waitGroupDone(groupHandle)
    return 1
}
t1 = bump(counter, 100, group)
t2 = bump(counter, 100, group)
syn.waitGroupWait(group)
r1 = await t1
r2 = await t2
print(syn.atomicGet(counter))
syn.waitGroupFree(group)
```
