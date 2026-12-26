/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * memory_trim.cpp - Reclaim executable mapping pages from the process image.
 */

#include "memory_trim.hpp"
#include <sys/mman.h>
#include <cstring>

extern "C" char __ehdr_start[];

namespace nevaarize {
namespace {

inline long madviseRaw(void* addr, size_t len, int advice) {
    register long rax __asm__("rax") = 28;
    register long rdi __asm__("rdi") = reinterpret_cast<long>(addr);
    register long rsi __asm__("rsi") = static_cast<long>(len);
    register long rdx __asm__("rdx") = advice;
    __asm__ volatile("syscall"
                     : "+a"(rax)
                     : "D"(rdi), "S"(rsi), "d"(rdx)
                     : "rcx", "r11", "memory");
    return rax;
}

inline uint16_t readU16(const uint8_t* p) {
    uint16_t value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

inline uint32_t readU32(const uint8_t* p) {
    uint32_t value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

inline uint64_t readU64(const uint8_t* p) {
    uint64_t value;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

} // namespace

void trimExecutableCodePages(size_t keepPrefixBytes) {
    const auto* base = reinterpret_cast<const uint8_t*>(__ehdr_start);
    if (base[0] != 0x7f || base[1] != 'E' || base[2] != 'L' || base[3] != 'F' ||
        base[4] != 2) {
        return;
    }
    const uint64_t phoff = readU64(base + 32);
    const uint16_t phentsize = readU16(base + 54);
    const uint16_t phnum = readU16(base + 56);
    if (phnum == 0 || phentsize != 56) return;
    const uint8_t* phdrs = base + phoff;
    uintptr_t first = UINTPTR_MAX;
    uintptr_t last = 0;
    for (uint16_t i = 0; i < phnum; ++i) {
        const uint8_t* ph = phdrs + static_cast<size_t>(i) * phentsize;
        if (readU32(ph) != 1) continue;
        const uint32_t pflags = readU32(ph + 4);
        if ((pflags & 2) != 0) continue;
        const uint64_t pvaddr = readU64(ph + 16);
        const uint64_t pmemsz = readU64(ph + 40);
        uintptr_t start = static_cast<uintptr_t>(pvaddr) & ~static_cast<uintptr_t>(4095);
        uintptr_t end = static_cast<uintptr_t>(pvaddr + pmemsz + 4095) &
                        ~static_cast<uintptr_t>(4095);
        if (end <= start) continue;
        if (start < first) first = start;
        if (end > last) last = end;
    }
    if (last <= first) return;
    uintptr_t start = first + keepPrefixBytes;
    if (start < first) start = first;
    start &= ~static_cast<uintptr_t>(4095);
    if (last > start) madviseRaw(reinterpret_cast<void*>(start), last - start, 4);
}

} // namespace nevaarize
