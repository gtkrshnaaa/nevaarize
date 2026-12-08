---
id: "148"
title: "Fix array/map print formatting and wire differential shrinker"
type: "fix"
status: "done"
created_at: "2026-02-14"
updated_at: "2026-02-14"
---

# [Fix] Array/map print formatting and differential shrinker

## Description
Two verified defects discovered during issue triage.

1. `print(array)` and `print(map)` emit raw heap addresses instead of element
   contents. Confirmed live: `examples/basics.nva` prints
   `Array: [Array at 0x5a57928f9a88]`.
2. The differential runner defines `shrink_source` but never calls it, so
   auto-minimization of failing seeds never happens despite being documented.

## Acceptance Criteria
- [x] `jit_print_value_no_newline` ARRAY case iterates elements using per-element type tags
- [x] `jit_print_value_no_newline` MAP case iterates entries instead of printing a pointer
- [x] `jit_print_array_no_newline` delegates to the element-iterating renderer
- [x] Shared-value recursion guarded against cycles and depth abuse
- [x] `shrink_source` wired into the differential failure path
- [x] Golden suite still passes with matching expectations
- [x] Examples output verified for element rendering

## Context / Notes
- Target files: `core/src/jit/jit_runtime.cpp`, `tests/differential/diff_runner.py`
- Array layout: `JITArray { magic, elemType, capacity, size, data[] }` with a
  parallel `uint8_t` tag array at `data + capacity` via `jit_array_type_tags`.
- Map layout: `JITMap { magic, padding, capacity, size, entries[] }` where
  `JITMapEntry { key, value, state, keyType, valType }`.
- Type tag numbering: 0 INT, 1 FLOAT, 2 BOOL, 3 NIL, 4 STRING, 5 ARRAY, 6 MAP,
  7 STRUCT.
