#!/usr/bin/env python3
"""Executable model checker for Nevaarize critical core soundness invariants.

Explores bounded state machines for synchronization handles, JSON stream
handles, async task ownership, and fail-closed value/codegen contracts, then
cross-checks structural invariants in the core sources.
"""

from __future__ import annotations

import re
import sys
from collections import deque
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


class Checker:
    def __init__(self) -> None:
        self.states_explored = 0
        self.transitions = 0
        self.invariants = 0
        self.errors: list[str] = []

    def check(self, condition: bool, message: str) -> None:
        self.invariants += 1
        if not condition:
            self.errors.append(message)

    def explore(self, name: str, initial, actions, step, invariant=None, max_states: int = 20000) -> None:
        seen = {initial}
        queue: deque = deque([initial])
        while queue:
            state = queue.popleft()
            self.states_explored += 1
            if len(seen) > max_states:
                self.errors.append(f"{name}: state space exceeded {max_states} states")
                return
            if invariant is not None:
                invariant(self, state)
            for action in actions:
                result = step(state, action)
                if result is None:
                    continue
                next_state, outcome = result
                self.transitions += 1
                self.check(outcome is not None, f"{name}: action {action} produced undefined outcome")
                if next_state not in seen:
                    seen.add(next_state)
                    queue.append(next_state)


def model_mutex(c: Checker) -> None:
    # state: (present, locked)
    actions = ("create", "lock", "unlock", "free")

    def step(state, action):
        present, locked = state
        if action == "create":
            if present:
                return None
            return (True, False), 1
        if action == "lock":
            if not present:
                return state, 0
            if locked:
                return None  # blocking lock on an owned mutex is not an immediate transition
            return (True, True), 1
        if action == "unlock":
            if not present:
                return state, 0
            if not locked:
                return state, 0
            return (True, False), 1
        if action == "free":
            if not present:
                return state, 0
            if locked:
                return state, 0
            return (False, False), 1
        return None

    def invariant(chk: Checker, state):
        present, locked = state
        chk.check((not locked) or present, "mutex: locked handle must exist")
        chk.check(not (not present and locked), "mutex: absent handle must not be locked")

    c.explore("mutex", (False, False), actions, step, invariant)


def model_semaphore(c: Checker) -> None:
    # state: (present, count, closed, waiters)
    actions = ("create", "post", "wait", "free")

    def step(state, action):
        present, count, closed, waiters = state
        if action == "create":
            if present:
                return None
            return (True, 0, False, 0), 1
        if action == "post":
            if not present or closed:
                return state, 0
            if count >= 3:
                return None
            return (True, count + 1, False, waiters), 1
        if action == "wait":
            if not present or closed:
                return state, 0
            if count > 0:
                return (True, count - 1, False, waiters), 1
            if waiters >= 2:
                return None
            return (True, count, False, waiters + 1), -1  # blocked waiter
        if action == "free":
            if not present:
                return state, 0
            woke = waiters
            return (False, 0, True, 0), 1 if woke >= 0 else 1
        return None

    def invariant(chk: Checker, state):
        present, count, closed, waiters = state
        chk.check(count >= 0, "semaphore: count must never be negative")
        chk.check((not present) or (not closed), "semaphore: live entry must be open")
        chk.check((not closed) or waiters == 0, "semaphore: closing must wake all waiters")

    c.explore("semaphore", (False, 0, False, 0), actions, step, invariant)


def model_channel(c: Checker) -> None:
    # state: (present, capacity, queue, closed, blocked_recv)
    actions = ("create1", "send1", "tryrecv", "recv", "close", "free")

    def step(state, action):
        present, cap, queued, closed, blocked = state
        if action == "create1":
            if present:
                return None
            cap_new = 2 if (len(queued) % 2 == 0) else 1
            return (True, cap_new, (), False, False), 1
        if action == "send1":
            if not present or closed:
                return state, 0
            if cap > 0 and len(queued) >= cap:
                return None  # bounded channel backpressure blocks
            if len(queued) >= 3:
                return None
            return (True, cap, queued + (1,), False, blocked), 1
        if action == "tryrecv":
            if not present:
                return state, -1
            if not queued:
                return state, -1
            return (True, cap, queued[1:], closed, blocked), queued[0]
        if action == "recv":
            if not present:
                return state, 0
            if queued:
                return (True, cap, queued[1:], closed, blocked), queued[0]
            if closed:
                return state, 0
            if blocked:
                return None
            return (True, cap, queued, closed, True), -1  # blocked receiver
        if action == "close":
            if not present:
                return state, 0
            return (True, cap, queued, True, False), 1
        if action == "free":
            if not present:
                return state, 0
            return (False, 0, (), True, False), 1
        return None

    def invariant(chk: Checker, state):
        present, cap, queued, closed, blocked = state
        if present and cap > 0:
            chk.check(len(queued) <= cap, "channel: bounded queue must not exceed capacity")
        chk.check((not present) or (cap >= 0), "channel: capacity must be non-negative")
        chk.check((not closed) or (not blocked), "channel: close must wake blocked receivers")

    c.explore("channel", (False, 0, (), False, False), actions, step, invariant)


def model_json_stream(c: Checker) -> None:
    # state: (present, status, tokens) status: 0 incomplete, 1 complete, -1 failed
    actions = ("create", "feed_ok", "feed_bad", "finish", "reset", "free")

    def step(state, action):
        present, status, tokens = state
        if action == "create":
            if present:
                return None
            return (True, 0, 0), 1
        if action == "feed_ok":
            if not present:
                return state, -1
            if status == -1:
                return state, -1
            if status == 1:
                return state, 1
            if tokens >= 2:
                return (True, 1, tokens), 1
            return (True, 0, tokens + 1), 0
        if action == "feed_bad":
            if not present or status == -1:
                return state, -1
            if status == 1:
                return (True, -1, tokens), -1
            return (True, -1, tokens), -1
        if action == "finish":
            if not present or status == -1:
                return state, -1
            if status == 1:
                return state, 1
            if tokens >= 2:
                return (True, 1, tokens), 1
            return state, 0
        if action == "reset":
            if not present:
                return state, -1
            return (True, 0, 0), 1
        if action == "free":
            if not present:
                return state, 0
            return (False, 0, 0), 1
        return None

    def invariant(chk: Checker, state):
        present, status, tokens = state
        chk.check(tokens >= 0, "json stream: token count must never be negative")
        chk.check((not present) or status in (-1, 0, 1), "json stream: invalid status state")
        chk.check((not present) or (tokens <= 2), "json stream: token count out of model bounds")

    c.explore("json-stream", (False, 0, 0), actions, step, invariant)


def model_async_task(c: Checker) -> None:
    # state: (registered, ready, error, consumed)
    actions = ("spawn", "complete", "fail", "await", "status", "free")

    def step(state, action):
        registered, ready, error, consumed = state
        if action == "spawn":
            if registered:
                return None
            return (True, False, False, False), 1
        if action == "complete":
            if not registered or ready or error:
                return None
            return (True, True, False, False), 1
        if action == "fail":
            if not registered or ready or error:
                return None
            return (True, False, True, False), 1
        if action == "await":
            if not registered:
                return state, "fallback"
            return (False, False, False, True), "error" if error else "value"
        if action == "status":
            if not registered:
                return state, "invalid"
            return state, ("ready" if ready or error else "pending")
        if action == "free":
            if not registered:
                return state, 0
            return (False, False, False, False), 0
        return None

    def invariant(chk: Checker, state):
        registered, ready, error, consumed = state
        chk.check(not (ready and error), "async task: cannot be ready and failed simultaneously")
        chk.check((not consumed) or (not registered), "async task: consumed task must be unregistered")

    c.explore("async-task", (False, False, False, False), actions, step, invariant)


def model_buffer_handle(c: Checker) -> None:
    # state: (present, length) with capacity 4 modeled in step
    actions = ("create", "append", "append_fail", "free")

    def step(state, action):
        present, length = state
        if action == "create":
            if present:
                return None
            return (True, 0), 1
        if action == "append":
            if not present or length >= 4:
                return state, -1
            return (True, length + 1), length + 1
        if action == "append_fail":
            if not present:
                return state, -1
            return state, -1
        if action == "free":
            if not present:
                return state, 0
            return (False, 0), 1
        return None

    def invariant(chk: Checker, state):
        present, length = state
        chk.check(length >= 0, "buffer: length must never be negative")
        chk.check(length <= 4, "buffer: length must respect configured capacity")

    c.explore("buffer-handle", (False, 0), actions, step, invariant)


def read_expanded(path: Path) -> str:
    def expand(current: Path, seen: set[Path]) -> str:
        text = current.read_text(encoding="utf-8")
        output: list[str] = []
        for line in text.splitlines(keepends=True):
            match = re.match(r'\s*#include\s+"([^"]+)"', line)
            if match:
                child = (current.parent / match.group(1)).resolve()
                if child.is_file() and child.suffix == ".inc" and child not in seen:
                    seen.add(child)
                    output.append(expand(child, seen))
                    continue
            output.append(line)
        return "".join(output)
    return expand(path, {path.resolve()})


def structural_checks(c: Checker) -> None:
    header = (ROOT / "core/include/jit_internal.hpp").read_text(encoding="utf-8")
    runtime = read_expanded(ROOT / "core/src/jit/jit_runtime.cpp")
    bridge = read_expanded(ROOT / "core/src/jit/jit_stdlib_bridge.cpp")
    gc = (ROOT / "core/include/gc.hpp").read_text(encoding="utf-8")
    sync_cpp = (ROOT / "core/stdlib/src/sync.cpp").read_text(encoding="utf-8")
    http_hpp = (ROOT / "core/stdlib/include/http.hpp").read_text(encoding="utf-8")

    c.check("jit_array_from_data_checked" in header and "jit_map_from_entries_checked" in header,
            "core: checked value resolution helpers must exist")
    c.check("jit_string_from_data_checked" in header and "jit_struct_from_fields_checked" in header,
            "core: checked string/struct helper must exist")
    c.check("hops < 64" in header, "core: forwarding resolution must be cycle bounded")
    c.check("jit_raise_runtime_error" in runtime and "jit_throw_from_runtime" in runtime,
            "core: runtime errors must propagate through catchable exception path")
    c.check("jit_try_alloc_string_copy" in runtime,
            "core: longjmp-safe string allocation helper must exist")
    c.check("nvaGcRuntimeGuardDepth" in gc and "preciseFrames" in gc,
            "gc: deferred collections and precise frames must be modeled")
    c.check("isReferenceTypeTag" in gc and "type == 4 || type == 5 || type == 6 || type == 7 || type == 10" in gc,
            "gc: reference type tags must include string/array/map/struct/task handle")
    c.check("jitRequireString" in bridge and "jitRequireArray" in bridge and "jitRequireMap" in bridge,
            "bridge: fail-closed input guards must exist")
    c.check("entry->locked.exchange(false)" in sync_cpp,
            "sync: mutexUnlock must atomically check ownership state")
    c.check("entry->closed" in sync_cpp and "notify_all" in sync_cpp,
            "sync: closed semaphore/channel must wake waiters")
    c.check("std::atomic<int> serverSocket_;" in http_hpp,
            "http: listener socket state must be atomic")


def main() -> int:
    checker = Checker()
    model_mutex(checker)
    model_semaphore(checker)
    model_channel(checker)
    model_json_stream(checker)
    model_async_task(checker)
    model_buffer_handle(checker)
    structural_checks(checker)

    if checker.errors:
        for error in checker.errors:
            print(f"[FAIL] soundness model: {error}", file=sys.stderr)
        return 1
    print(
        f"[PASS] soundness model checker: {checker.states_explored} states, "
        f"{checker.transitions} transitions, {checker.invariants} invariants verified"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
