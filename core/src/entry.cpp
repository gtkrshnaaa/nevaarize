/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * entry.cpp - Minimal static process entry and early file-map fault policy.
 */

#include <cstdint>
#include "code_layout.hpp"

namespace {
extern "C" char __ehdr_start[];
extern "C" char _edata[];
extern "C" int main(int argc, char** argv, char** envp);
}

extern "C" uintptr_t nva_main_stack_frame = 0;
extern "C" void* __dso_handle = &__dso_handle;

extern "C" __attribute__((no_stack_protector)) NEVAARIZE_HOT_CODE void _init() {}
extern "C" __attribute__((no_stack_protector)) NEVAARIZE_HOT_CODE void _fini() {}
extern "C" __attribute__((no_stack_protector)) NEVAARIZE_HOT_CODE void _dl_relocate_static_pie() {}

#if defined(__x86_64__)
__asm__(
    ".globl _DYNAMIC\n"
    ".set _DYNAMIC, 0\n"

    ".section .text.hot,\"ax\",@progbits\n"
    ".globl _start\n"
    ".type _start,@function\n"
    "_start:\n"
    "  mov %rsp, nva_main_stack_frame(%rip)\n"
    "  mov %rdx, %r10\n"
    "  lea __ehdr_start(%rip), %rdi\n"
    "  lea _edata(%rip), %rsi\n"
    "  add $4095, %rsi\n"
    "  and $-4096, %rsi\n"
    "  sub %rdi, %rsi\n"
    "  mov $1, %edx\n"
    "  mov $28, %eax\n"
    "  syscall\n"
    "  mov %r10, %rdx\n"
    "  xor %ebp, %ebp\n"
    "  mov %rdx, %r9\n"
    "  pop %rsi\n"
    "  mov %rsp, %rdx\n"
    "  and $-16, %rsp\n"
    "  push %rax\n"
    "  push %rsp\n"
    "  xor %r8d, %r8d\n"
    "  xor %ecx, %ecx\n"
    "  mov $main, %rdi\n"
    "  call __libc_start_main\n"
    "  hlt\n"
    ".size _start, .-_start\n"
);
#endif
