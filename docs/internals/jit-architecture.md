# Nevaarize JIT Architecture and Runtime Internals

## 1. Architectural Overview

Nevaarize compiles source code directly from an Abstract Syntax Tree (AST) into executable Linux x86-64 machine code at runtime. The compiler emits raw machine instructions into memory pages allocated via `mmap`, adjusts page permissions using `mprotect`, and executes compiled subroutines without intermediary bytecode or virtual machine interpreters.

```
+--------------------+      +--------------------+      +--------------------+
|  Nevaarize Source  | ---> |   Lexer & Parser   | ---> |        AST         |
+--------------------+      +--------------------+      +--------------------+
                                                                  |
                                                                  v
+--------------------+      +--------------------+      +--------------------+
| Native x86-64 Exec | <--- |  Executable Memory | <--- |    JIT Compiler    |
| (Direct CPU Run)   |      | (mprotect RX pages)|      |   (codeGen.cpp)    |
+--------------------+      +--------------------+      +--------------------+
```

---

## 2. Dual-Word Stack Frame Layout

All variables and expression intermediates in Nevaarize stack frames follow a dual-word 16-byte representation. Each variable slot contains:
1. **Value Word (`[rbp - offset]`)**: 64-bit payload containing a signed integer, an IEEE-754 double-precision float bitcast, or a heap pointer to a heap-allocated structure.
2. **Type Tag Word (`[rbp - offset + 8]`)**: 64-bit integer tag defining the active runtime type.

### Type Tag Reference

| Type Tag ID | Type Name | Value Representation |
|:---|:---|:---|
| `0` | `INT` | 64-bit signed integer |
| `1` | `FLOAT` | 64-bit IEEE-754 double precision bits |
| `2` | `BOOL` | `0` (false) or `1` (true) |
| `3` | `NIL` | `0` (null reference) |
| `4` | `STRING` | Pointer to `JITString` data buffer |
| `5` | `ARRAY` | Pointer to `JITArray` elements buffer |
| `6` | `MAP` | Pointer to `JITMap` instance |
| `7` | `STRUCT` | Pointer to `JITStruct` instance |
| `8` | `FUNCTION`| Pointer to compiled function subroutine |
| `9` | `NATIVE` | Native standard library function |
| `10` | `ASYNC_HANDLE` | Pointer to worker task handle |

### Stack Frame Structure

```
                  +-------------------------------+
                  |  Return Address               |  [rbp + 8]
                  +-------------------------------+
       RBP ---->  |  Saved Caller RBP             |  [rbp + 0]
                  +-------------------------------+
                  |  Slot 0: Value (64 bits)      |  [rbp - 8]
                  |  Slot 0: Type Tag (64 bits)   |  [rbp - 16]
                  +-------------------------------+
                  |  Slot 1: Value (64 bits)      |  [rbp - 24]
                  |  Slot 1: Type Tag (64 bits)   |  [rbp - 32]
                  +-------------------------------+
                  |  ... Local Variable Slots ... |
                  +-------------------------------+
       RSP ---->  |  Temporary Spill / Arg Area   |  [Aligned to 16 bytes]
                  +-------------------------------+
```

The function prologue emits:
```assembly
push rbp
mov  rbp, rsp
sub  rsp, <stack_size_placeholder>
```
The stack allocation size is computed during AST compilation and backpatched into the prologue operand once all local variables and temporary expression slots have been resolved.

---

## 3. Register Allocator & Loop Optimizations

The JIT compiler manages general-purpose registers (GPRs) and Streaming SIMD Extensions registers (XMM0 through XMM7).

### Register Allocator Strategy
- Available scratch GPRs: `RAX`, `RCX`, `RDX`, `RSI`, `RDI`, `R8`, `R9`, `R10`, `R11`.
- Callee-preserved GPRs: `RBX`, `R12`, `R13`, `R14`, `R15`.
- Call ABI: Follows System V AMD64 ABI convention. Integer and pointer arguments are mapped to `RDI`, `RSI`, `RDX`, `RCX`, `R8`, `R9`. Floating-point arguments are passed in `XMM0` through `XMM7`.

### Loop Optimizations
1. **GPR Register Pinning**: Hot loop counters and induction variables are analyzed before loop code generation. The most frequently accessed integer variables are pinned to dedicated GPRs (e.g. `R12`, `R13`) throughout the loop body, eliminating stack reads and writes.
2. **XMM Float Pinning**: Floating-point loop accumulators and frequently updated float variables are pinned to `XMM` registers (`XMM1` through `XMM7`), keeping computations in hardware vector registers.
3. **Constant Hoisting**: Floating-point literals referenced within loops are preloaded into `XMM` registers outside the loop pre-header, preventing redundant memory lookups.
4. **Shadow and Packed Accumulators**: Floating-point reduction loops allocate independent packed double accumulators and block-counted iteration checks to break carry dependency chains while preserving scalar tail semantics.
5. **Counted Block Loops**: Canonical counted loops for integer arrays, in-place string appends, and struct field updates emit unrolled block bodies with one bounds/capacity check per block. Counted array loops reserve exact capacity before entry when the active memory budget allows it, and speculative reservations fall back to incremental growth when a budget would be exceeded.
6. **Compact Small-Integer Arrays**: Empty integer arrays use a packed 32-bit representation that widens automatically to 64-bit elements or mixed-tag storage when values or element types require it. Forwarded aliases from array growth are resolved through forwarding pointers in runtime accessors and guarded in inline fast paths.
7. **Immutable String Append Fast Path**: Counted append loops allocate a fresh buffer once before entry to preserve aliasing semantics, then fill bytes inline per block and use a runtime helper only for first-block allocation or growth. Tail iterations use an inline variable-length fill.

---

## 4. Garbage Collection Integration

Nevaarize employs a compact-header generational mark-sweep garbage collector with explicit root handles, type-tagged object tracing, exact live-payload hash validation, a configurable heap byte budget, and cycle-safe async value cloning. New objects allocate in the young generation; minor collections trace roots plus old-generation containers and sweep only the young list, aging survivors on the first cycle and promoting them to the old generation on the second. A major full collection runs every eight minor cycles or when the byte budget requires it.

### Memory Organization
- **GC Heap**: Exact-size objects tracked in an object list and open-addressed payload lookup table. Small allocations use `calloc`; allocations of 64 KiB or more use anonymous `mmap` and are returned with `munmap` during sweep to keep peak RSS tied to live data.
- **Collection Triggering**: Minor collections run before a young allocation would cross the adaptive young byte or allocation threshold, and a full collection runs every eight minor cycles, before a budget-exceeding allocation, or when a large reservation requires it. The header young bit lives beside the mark and arena bits without changing the 16-byte header layout.
- **Shared Memory (`SharedMemoryRegion`)**: Exact-size on-demand blocks protected by a mutex for cross-thread asynchronous task payloads and immortal compile-time strings.
- **Optional Verification**: Setting `NEVAARIZE_GC_VERIFY=1` runs `verifyInvariants()` after every collection and aborts on bookkeeping divergence.

### Precise Roots and Typed Object Tracing
Runtime helpers and JIT bridges root values explicitly with `RootHandle` or `RootSet`. Each handle registers a stable pointer slot with the collector and removes it on scope exit. Every JIT frame registers an exact slot map for its allocated locals and temporaries:

1. **Explicit Roots**: `markFromRoots()` walks registered root handles and validates each value through the exact live-payload lookup table.
2. **Precise JIT Frame Maps**: The prologue calls `jit_gc_frame_push(rbp, scanBytes)` with the function's exact allocated slot range and the epilogue/unwind path calls `jit_gc_frame_pop_rbp(rbp)`. The collector reads only the first word of each 16-byte slot inside that range; it never scans arbitrary stack words, saved return addresses, or stale native helper frames.
3. **Safepoint Register Snapshots**: An in-image trampoline saves XMM0-XMM15 and all 15 general-purpose registers, calls `jit_gc_safepoint_impl`, and restores them. JIT safepoints are emitted before runtime calls, allocation-capable expressions/statements, and loop preheader reservations.
4. **Deferred Helper Collection**: `JITExecutionGuard` increments `nvaGcRuntimeGuardDepth`. Runtime helpers allocate with collection deferred, so unrooted C++ locals cannot be invalidated; collection resumes at the next JIT safepoint while the frame map and saved registers are exact.
5. **Typed Container Tracing**:
   - `JITArray` traces live elements only when the array element type is a reference type; mixed arrays consult the per-element type tag byte, packed int32 arrays are skipped, and forwarded aliases trace their replacement pointer.
   - `JITMap` traces occupied entries only when their key or value type tag is a reference type, and forwarded map aliases trace their replacement pointer.
   - `JITStruct` traces each field only when its companion type tag is a reference type.
   - `JITString` has no nested pointers and is never traversed.
6. **Generational Sweep**: Minor sweep frees unmarked young objects, ages marked young survivors on the first minor collection, and promotes them to the old list on the second while registering reference-capable old containers for future old-to-young tracing. Major sweep marks both lists, migrates survivors to the old list, and clears stale old-container entries. Unmarked objects are removed from the lookup table, headers unlinked, and mmap blocks returned to the kernel.

### JIT Code Image Verification
Before any emitted image can execute, the compiler validates a set of executable invariants and fails closed with an explicit runtime error if any check fails:

- `CodeBuffer` patch operations reject out-of-range offsets.
- The 20-byte prologue encoding, 16-byte aligned stack frame size, and final `ret` byte are verified after all patches resolve.
- Standalone function offsets must be in range and 16-byte aligned, and no unresolved call/address patches may remain.
- `ExecutableMemory` rejects empty writes and failed mapping or `mprotect` transitions, grows maps atomically on demand, and records writable versus executable state so code only runs after a successful RX transition.
- Rapid JIT fast paths guard receiver type, forwarding state, element type, capacity, and numeric range before touching memory, and branch to the typed runtime helper on any mismatch.

---

## 5. Hardware Trap Recovery & Signal Handling

To provide reliable language-level exception handling for memory faults and mathematical anomalies, the runtime installs POSIX signal handlers on an alternate signal stack (`sigaltstack`):

- `SIGSEGV`: Catches invalid memory dereferences, out-of-bounds heap indexing, and null pointer traversals.
- `SIGFPE`: Catches integer division by zero and floating-point exceptions.

### Safe Transition Protocol (`JITExecutionGuard`)
When JIT code faults, the signal handler performs `siglongjmp` back to the execution boundary, converting the hardware fault into a Nevaarize runtime exception.

To ensure foreign C++ runtime allocations and RAII destructors are never bypassed during JIT-to-runtime transitions, external FFI and standard library calls are wrapped in `JITExecutionGuard`:

```cpp
struct JITExecutionGuard {
    bool was_in_jit;
    JITExecutionGuard() {
        was_in_jit = in_jit_execution;
        in_jit_execution = false;
    }
    ~JITExecutionGuard() {
        in_jit_execution = was_in_jit;
    }
};
```
Inside standard library subroutines, `in_jit_execution` is disabled, allowing native C++ exceptions and operating system signals to follow standard handler unwinding paths without stack corruption.

---

## 6. Interactive REPL Execution Model

In REPL mode, Nevaarize maintains execution state across interactive turns:
1. **Persistent Symbol Table**: Global variables declared in previous evaluations are preserved in `replVariables`.
2. **State Synchronization**: On each evaluation turn, prologue code reloads persistent variables into their designated stack slots, and epilogue code writes modified values back into the persistent symbol map.
3. **Memory Write Unprotection**: Compiled executable pages are kept writable (`PROT_READ | PROT_WRITE`) during compilation and code generation, then toggled to executable (`PROT_READ | PROT_EXEC`) prior to CPU invocation.
4. **AST Retention**: User function definitions are retained across turns via `retainReplAST()` to prevent dangling references in JIT function descriptors.
