/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * CodeGen.cpp - Nevaarize Linux x86-64 Code Generator Implementation
 *
 * Direct machine code emission for Linux x86-64.
 */

#include "codeGen.hpp"
#include "code_layout.hpp"

#ifdef __linux__
#include <sys/mman.h>
#include <cstring>
#if defined(__x86_64__) && !defined(MAP_32BIT)
#define MAP_32BIT 0x40
#endif
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace nevaarize {

void CodeGenerator::generate(const IRFunction& func) {
    // Function prologue
    emitPush(X64Reg::RBP);
    emitMov(X64Reg::RBP, X64Reg::RSP);

    // Reserve fixed stack slots covering locals + IR virtual registers
    uint32_t maxSlotIndex = func.localCount;
    for (const auto& block : func.blocks) {
        for (const auto& inst : block.instructions) {
            if (inst.dest != IR_INVALID) maxSlotIndex = std::max(maxSlotIndex, inst.dest + 1);
            if (inst.src1 != IR_INVALID) maxSlotIndex = std::max(maxSlotIndex, inst.src1 + 1);
            if (inst.src2 != IR_INVALID) maxSlotIndex = std::max(maxSlotIndex, inst.src2 + 1);
        }
    }
    if (maxSlotIndex > 0) {
        size_t stackSize = static_cast<size_t>(maxSlotIndex) * 8;
        stackSize = (stackSize + 15) & ~15;
        emitMovImm32(X64Reg::RAX, static_cast<int32_t>(stackSize));
        emitSub(X64Reg::RSP, X64Reg::RAX);
    }

    auto slotDisp = [](IRIndex idx) -> int32_t {
        return -static_cast<int32_t>((idx + 1) * 8);
    };
    auto emitLoadSlot = [&](X64Reg dst, IRIndex idx) {
        int32_t disp = slotDisp(idx);
        emitRex(true, static_cast<uint8_t>(dst) >= 8, false, false);
        buffer.emit8(0x8B);
        buffer.emit8(0x85 | ((static_cast<uint8_t>(dst) & 0x7) << 3));
        buffer.emit32(static_cast<uint32_t>(disp));
    };
    auto emitStoreSlot = [&](IRIndex idx, X64Reg src) {
        int32_t disp = slotDisp(idx);
        emitRex(true, static_cast<uint8_t>(src) >= 8, false, false);
        buffer.emit8(0x89);
        buffer.emit8(0x85 | ((static_cast<uint8_t>(src) & 0x7) << 3));
        buffer.emit32(static_cast<uint32_t>(disp));
    };

    std::vector<size_t> blockOffsets(func.blocks.size(), 0);
    struct PatchSite { size_t immOffset; size_t targetBlock; };
    std::vector<PatchSite> patches;

    for (size_t i = 0; i < func.blocks.size(); ++i) {
        const BasicBlock& block = func.blocks[i];
        blockOffsets[i] = buffer.getOffset();
        labels[block.label] = buffer.getOffset();

        for (const IRInst& inst : block.instructions) {
            switch (inst.opcode) {
                case IROpcode::CONST_INT:
                case IROpcode::CONST_BOOL:
                    emitMovImm64(X64Reg::RAX, inst.intVal);
                    if (inst.dest != IR_INVALID) emitStoreSlot(inst.dest, X64Reg::RAX);
                    break;

                case IROpcode::LOAD_VAR:
                    if (inst.src1 != IR_INVALID && inst.dest != IR_INVALID) {
                        emitLoadSlot(X64Reg::RAX, inst.src1);
                        emitStoreSlot(inst.dest, X64Reg::RAX);
                    }
                    break;

                case IROpcode::STORE_VAR:
                    if (inst.src1 != IR_INVALID && inst.dest != IR_INVALID) {
                        emitLoadSlot(X64Reg::RAX, inst.src1);
                        emitStoreSlot(inst.dest, X64Reg::RAX);
                    }
                    break;

                case IROpcode::ADD:
                    emitLoadSlot(X64Reg::RAX, inst.src1);
                    emitLoadSlot(X64Reg::RCX, inst.src2);
                    emitAdd(X64Reg::RAX, X64Reg::RCX);
                    if (inst.dest != IR_INVALID) emitStoreSlot(inst.dest, X64Reg::RAX);
                    break;

                case IROpcode::SUB:
                    emitLoadSlot(X64Reg::RAX, inst.src1);
                    emitLoadSlot(X64Reg::RCX, inst.src2);
                    emitSub(X64Reg::RAX, X64Reg::RCX);
                    if (inst.dest != IR_INVALID) emitStoreSlot(inst.dest, X64Reg::RAX);
                    break;

                case IROpcode::MUL:
                    emitLoadSlot(X64Reg::RAX, inst.src1);
                    emitLoadSlot(X64Reg::RCX, inst.src2);
                    emitMul(X64Reg::RCX);
                    if (inst.dest != IR_INVALID) emitStoreSlot(inst.dest, X64Reg::RAX);
                    break;

                case IROpcode::DIV:
                    emitLoadSlot(X64Reg::RAX, inst.src1);
                    emitLoadSlot(X64Reg::RCX, inst.src2);
                    buffer.emit8(0x48); buffer.emit8(0x99); // cqo
                    emitDiv(X64Reg::RCX);
                    if (inst.dest != IR_INVALID) emitStoreSlot(inst.dest, X64Reg::RAX);
                    break;

                case IROpcode::MOD:
                    emitLoadSlot(X64Reg::RAX, inst.src1);
                    emitLoadSlot(X64Reg::RCX, inst.src2);
                    buffer.emit8(0x48); buffer.emit8(0x99); // cqo
                    emitDiv(X64Reg::RCX);
                    if (inst.dest != IR_INVALID) emitStoreSlot(inst.dest, X64Reg::RDX);
                    break;

                case IROpcode::NEG:
                    emitLoadSlot(X64Reg::RAX, inst.src1);
                    emitNeg(X64Reg::RAX);
                    if (inst.dest != IR_INVALID) emitStoreSlot(inst.dest, X64Reg::RAX);
                    break;

                case IROpcode::EQ:
                case IROpcode::NEQ:
                case IROpcode::LT:
                case IROpcode::LTE:
                case IROpcode::GT:
                case IROpcode::GTE: {
                    emitLoadSlot(X64Reg::RAX, inst.src1);
                    emitLoadSlot(X64Reg::RCX, inst.src2);
                    emitCmp(X64Reg::RAX, X64Reg::RCX);
                    uint8_t cc = 0x94;
                    if (inst.opcode == IROpcode::NEQ) cc = 0x95;
                    else if (inst.opcode == IROpcode::LT) cc = 0x9C;
                    else if (inst.opcode == IROpcode::LTE) cc = 0x9E;
                    else if (inst.opcode == IROpcode::GT) cc = 0x9F;
                    else if (inst.opcode == IROpcode::GTE) cc = 0x9D;
                    buffer.emit8(0x0F); buffer.emit8(cc); buffer.emit8(0xC0);
                    buffer.emit8(0x48); buffer.emit8(0x0F); buffer.emit8(0xB6); buffer.emit8(0xC0);
                    if (inst.dest != IR_INVALID) emitStoreSlot(inst.dest, X64Reg::RAX);
                    break;
                }

                case IROpcode::JUMP:
                    emitJmp(0);
                    if (inst.intVal >= 0 && static_cast<size_t>(inst.intVal) < func.blocks.size()) {
                        patches.push_back({buffer.getOffset() - 4, static_cast<size_t>(inst.intVal)});
                    }
                    break;

                case IROpcode::JUMP_IF:
                    emitLoadSlot(X64Reg::RAX, inst.src1);
                    emitTest(X64Reg::RAX, X64Reg::RAX);
                    emitJne(0);
                    if (inst.intVal >= 0 && static_cast<size_t>(inst.intVal) < func.blocks.size()) {
                        patches.push_back({buffer.getOffset() - 4, static_cast<size_t>(inst.intVal)});
                    }
                    break;

                case IROpcode::JUMP_IF_NOT:
                    emitLoadSlot(X64Reg::RAX, inst.src1);
                    emitTest(X64Reg::RAX, X64Reg::RAX);
                    emitJe(0);
                    if (inst.intVal >= 0 && static_cast<size_t>(inst.intVal) < func.blocks.size()) {
                        patches.push_back({buffer.getOffset() - 4, static_cast<size_t>(inst.intVal)});
                    }
                    break;

                case IROpcode::RETURN:
                    if (inst.src1 != IR_INVALID) emitLoadSlot(X64Reg::RAX, inst.src1);
                    emitMov(X64Reg::RSP, X64Reg::RBP);
                    emitPop(X64Reg::RBP);
                    emitRet();
                    break;

                case IROpcode::NOP:
                    emitNop();
                    break;

                default:
                    break;
            }
        }
    }

    for (const auto& p : patches) {
        int32_t rel = static_cast<int32_t>(blockOffsets[p.targetBlock]) - static_cast<int32_t>(p.immOffset + 4);
        buffer.patch32(p.immOffset, static_cast<uint32_t>(rel));
    }

    // Function epilogue (if no explicit return)
    emitMov(X64Reg::RSP, X64Reg::RBP);
    emitPop(X64Reg::RBP);
    emitRet();
}

void CodeGenerator::emitRex(bool w, bool r, bool x, bool b) {
    uint8_t rex = 0x40;
    if (w) rex |= 0x08;
    if (r) rex |= 0x04;
    if (x) rex |= 0x02;
    if (b) rex |= 0x01;
    buffer.emit8(rex);
}

void CodeGenerator::emitPush(X64Reg reg) {
    uint8_t regNum = static_cast<uint8_t>(reg) & 0x7;
    if (static_cast<uint8_t>(reg) >= 8) {
        emitRex(false, false, false, true);
    }
    buffer.emit8(0x50 + regNum);
}

void CodeGenerator::emitPop(X64Reg reg) {
    uint8_t regNum = static_cast<uint8_t>(reg) & 0x7;
    if (static_cast<uint8_t>(reg) >= 8) {
        emitRex(false, false, false, true);
    }
    buffer.emit8(0x58 + regNum);
}

void CodeGenerator::emitMov(X64Reg dst, X64Reg src) {
    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
    bool srcHigh = static_cast<uint8_t>(src) >= 8;
    emitRex(true, srcHigh, false, dstHigh);
    buffer.emit8(0x89);
    buffer.emit8(0xC0 | ((static_cast<uint8_t>(src) & 0x7) << 3) | (static_cast<uint8_t>(dst) & 0x7));
}

void CodeGenerator::emitMovImm64(X64Reg dst, int64_t imm) {
    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
    emitRex(true, false, false, dstHigh);
    buffer.emit8(0xB8 + (static_cast<uint8_t>(dst) & 0x7));
    buffer.emit64(static_cast<uint64_t>(imm));
}

void CodeGenerator::emitMovImm32(X64Reg dst, int32_t imm) {
    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
    if (dstHigh) {
        emitRex(false, false, false, true);
    }
    buffer.emit8(0xB8 + (static_cast<uint8_t>(dst) & 0x7));
    buffer.emit32(static_cast<uint32_t>(imm));
}

void CodeGenerator::emitAdd(X64Reg dst, X64Reg src) {
    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
    bool srcHigh = static_cast<uint8_t>(src) >= 8;
    emitRex(true, srcHigh, false, dstHigh);
    buffer.emit8(0x01);
    buffer.emit8(0xC0 | ((static_cast<uint8_t>(src) & 0x7) << 3) | (static_cast<uint8_t>(dst) & 0x7));
}

void CodeGenerator::emitSub(X64Reg dst, X64Reg src) {
    bool dstHigh = static_cast<uint8_t>(dst) >= 8;
    bool srcHigh = static_cast<uint8_t>(src) >= 8;
    emitRex(true, srcHigh, false, dstHigh);
    buffer.emit8(0x29);
    buffer.emit8(0xC0 | ((static_cast<uint8_t>(src) & 0x7) << 3) | (static_cast<uint8_t>(dst) & 0x7));
}

void CodeGenerator::emitMul(X64Reg src) {
    bool srcHigh = static_cast<uint8_t>(src) >= 8;
    emitRex(true, false, false, srcHigh);
    buffer.emit8(0xF7);
    buffer.emit8(0xE0 | (static_cast<uint8_t>(src) & 0x7));
}

void CodeGenerator::emitDiv(X64Reg src) {
    bool srcHigh = static_cast<uint8_t>(src) >= 8;
    emitRex(true, false, false, srcHigh);
    buffer.emit8(0xF7);
    buffer.emit8(0xF0 | (static_cast<uint8_t>(src) & 0x7));
}

void CodeGenerator::emitNeg(X64Reg reg) {
    bool regHigh = static_cast<uint8_t>(reg) >= 8;
    emitRex(true, false, false, regHigh);
    buffer.emit8(0xF7);
    buffer.emit8(0xD8 | (static_cast<uint8_t>(reg) & 0x7));
}

void CodeGenerator::emitCmp(X64Reg a, X64Reg b) {
    bool aHigh = static_cast<uint8_t>(a) >= 8;
    bool bHigh = static_cast<uint8_t>(b) >= 8;
    emitRex(true, bHigh, false, aHigh);
    buffer.emit8(0x39);
    buffer.emit8(0xC0 | ((static_cast<uint8_t>(b) & 0x7) << 3) | (static_cast<uint8_t>(a) & 0x7));
}

void CodeGenerator::emitTest(X64Reg a, X64Reg b) {
    bool aHigh = static_cast<uint8_t>(a) >= 8;
    bool bHigh = static_cast<uint8_t>(b) >= 8;
    emitRex(true, bHigh, false, aHigh);
    buffer.emit8(0x85);
    buffer.emit8(0xC0 | ((static_cast<uint8_t>(b) & 0x7) << 3) | (static_cast<uint8_t>(a) & 0x7));
}

void CodeGenerator::emitJmp(int32_t offset) {
    buffer.emit8(0xE9);
    buffer.emit32(static_cast<uint32_t>(offset));
}

void CodeGenerator::emitJe(int32_t offset) {
    buffer.emit8(0x0F);
    buffer.emit8(0x84);
    buffer.emit32(static_cast<uint32_t>(offset));
}

void CodeGenerator::emitJne(int32_t offset) {
    buffer.emit8(0x0F);
    buffer.emit8(0x85);
    buffer.emit32(static_cast<uint32_t>(offset));
}

void CodeGenerator::emitJl(int32_t offset) {
    buffer.emit8(0x0F);
    buffer.emit8(0x8C);
    buffer.emit32(static_cast<uint32_t>(offset));
}

void CodeGenerator::emitJle(int32_t offset) {
    buffer.emit8(0x0F);
    buffer.emit8(0x8E);
    buffer.emit32(static_cast<uint32_t>(offset));
}

void CodeGenerator::emitJg(int32_t offset) {
    buffer.emit8(0x0F);
    buffer.emit8(0x8F);
    buffer.emit32(static_cast<uint32_t>(offset));
}

void CodeGenerator::emitJge(int32_t offset) {
    buffer.emit8(0x0F);
    buffer.emit8(0x8D);
    buffer.emit32(static_cast<uint32_t>(offset));
}

void CodeGenerator::emitCall(X64Reg reg) {
    bool regHigh = static_cast<uint8_t>(reg) >= 8;
    if (regHigh) {
        emitRex(false, false, false, true);
    }
    buffer.emit8(0xFF);
    buffer.emit8(0xD0 | (static_cast<uint8_t>(reg) & 0x7));
}

void CodeGenerator::emitCallRel(int32_t offset) {
    buffer.emit8(0xE8);
    buffer.emit32(static_cast<uint32_t>(offset));
}

void CodeGenerator::emitRet() {
    buffer.emit8(0xC3);
}

void CodeGenerator::emitNop() {
    buffer.emit8(0x90);
}

// Executable memory implementation
NEVAARIZE_HOT_CODE static void* nvaMapExecutableMemory(size_t sz) {
#ifdef __linux__
    int mapFlags = MAP_PRIVATE | MAP_ANONYMOUS;
#if defined(__x86_64__) && defined(MAP_32BIT)
    int lowFlags = mapFlags | MAP_32BIT;
    void* low = mmap(nullptr, sz, PROT_READ | PROT_WRITE, lowFlags, -1, 0);
    if (low != MAP_FAILED) return low;
#endif
    void* any = mmap(nullptr, sz, PROT_READ | PROT_WRITE, mapFlags, -1, 0);
    return any == MAP_FAILED ? nullptr : any;
#else
    (void)sz;
    return nullptr;
#endif
}

NEVAARIZE_HOT_CODE ExecutableMemory::ExecutableMemory(size_t sz) : memory(nullptr), size(sz) {
#ifdef __linux__
    memory = nvaMapExecutableMemory(sz);
#elif defined(_WIN32)
    memory = VirtualAlloc(nullptr, sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#endif
}

NEVAARIZE_HOT_CODE ExecutableMemory::~ExecutableMemory() {
    if (memory) {
#ifdef __linux__
        munmap(memory, size);
#elif defined(_WIN32)
        VirtualFree(memory, 0, MEM_RELEASE);
#endif
    }
}

NEVAARIZE_HOT_CODE bool ExecutableMemory::write(const uint8_t* data, size_t dataSize) {
    if (!memory || !data || dataSize == 0) return false;
    if (dataSize > size) {
        size_t newSize = ((dataSize * 2) + 4095) & ~static_cast<size_t>(4095);
        if (newSize < dataSize) return false;
#ifdef __linux__
        void* newMemory = nvaMapExecutableMemory(newSize);
        if (!newMemory) return false;
        munmap(memory, size);
        memory = newMemory;
        size = newSize;
        executable = false;
#elif defined(_WIN32)
        void* newMemory = VirtualAlloc(nullptr, newSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!newMemory) return false;
        VirtualFree(memory, 0, MEM_RELEASE);
        memory = newMemory;
        size = newSize;
        executable = false;
#else
        return false;
#endif
    }
    if (executable) {
#ifdef __linux__
        if (mprotect(memory, protectedSize, PROT_READ | PROT_WRITE) != 0) return false;
#elif defined(_WIN32)
        DWORD oldProtect;
        if (!VirtualProtect(memory, protectedSize, PAGE_READWRITE, &oldProtect)) return false;
#else
        return false;
#endif
        executable = false;
    }
    std::memcpy(memory, data, dataSize);
    usedSize = dataSize;
    return true;
}

NEVAARIZE_HOT_CODE bool ExecutableMemory::makeExecutable() {
    if (!memory) return false;
    size_t guardSize = usedSize > 0 ? ((usedSize + 4095) & ~static_cast<size_t>(4095)) : size;
    if (guardSize > size) guardSize = size;
    protectedSize = guardSize;
#ifdef __linux__
    if (mprotect(memory, guardSize, PROT_READ | PROT_EXEC) != 0) return false;
    executable = true;
    return true;
#elif defined(_WIN32)
    DWORD oldProtect;
    if (!VirtualProtect(memory, guardSize, PAGE_EXECUTE_READ, &oldProtect)) return false;
    executable = true;
    return true;
#else
    return false;
#endif
}

} // namespace nevaarize
