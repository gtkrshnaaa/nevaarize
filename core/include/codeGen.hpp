/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * CodeGen.hpp - Nevaarize Linux x86-64 Code Generator
 *
 * Direct machine code generation for Linux x86-64 architecture.
 * No external assembler, pure native code emission.
 */

#ifndef NEVAARIZE_CODEGEN_HPP
#define NEVAARIZE_CODEGEN_HPP

#include "ir.hpp"
#include <cstdint>
#include <stdexcept>
#include <vector>
#include <cstdlib>
#include <cstring>
#include <new>
#include <unordered_map>

namespace nevaarize {

/**
 * Linux x86-64 register enumeration.
 */
enum class X64Reg : uint8_t {
    RAX = 0, RCX = 1, RDX = 2, RBX = 3,
    RSP = 4, RBP = 5, RSI = 6, RDI = 7,
    R8  = 8, R9  = 9, R10 = 10, R11 = 11,
    R12 = 12, R13 = 13, R14 = 14, R15 = 15,

    XMM0 = 16, XMM1 = 17, XMM2 = 18, XMM3 = 19,
    XMM4 = 20, XMM5 = 21, XMM6 = 22, XMM7 = 23
};

/**
 * Machine code buffer for direct emission.
 */
class CodeBuffer {
public:
    CodeBuffer() = default;
    ~CodeBuffer() { std::free(data_); }
    CodeBuffer(const CodeBuffer& other) { copyFrom(other); }
    CodeBuffer& operator=(const CodeBuffer& other) {
        if (this != &other) {
            std::free(data_);
            data_ = nullptr;
            size_ = 0;
            cap_ = 0;
            copyFrom(other);
        }
        return *this;
    }
    CodeBuffer(CodeBuffer&& other) noexcept
        : data_(other.data_), size_(other.size_), cap_(other.cap_) {
        other.data_ = nullptr;
        other.size_ = 0;
        other.cap_ = 0;
    }
    CodeBuffer& operator=(CodeBuffer&& other) noexcept {
        if (this != &other) {
            std::free(data_);
            data_ = other.data_;
            size_ = other.size_;
            cap_ = other.cap_;
            other.data_ = nullptr;
            other.size_ = 0;
            other.cap_ = 0;
        }
        return *this;
    }

    [[gnu::always_inline]] void emit8(uint8_t byte) {
        if (__builtin_expect(size_ == cap_, 0)) grow(1);
        data_[size_++] = byte;
    }

    void emit16(uint16_t value) {
        emit8(static_cast<uint8_t>(value & 0xFF));
        emit8(static_cast<uint8_t>((value >> 8) & 0xFF));
    }

    void emit32(uint32_t value) {
        emit8(static_cast<uint8_t>(value & 0xFF));
        emit8(static_cast<uint8_t>((value >> 8) & 0xFF));
        emit8(static_cast<uint8_t>((value >> 16) & 0xFF));
        emit8(static_cast<uint8_t>((value >> 24) & 0xFF));
    }

    void emit64(uint64_t value) {
        emit32(static_cast<uint32_t>(value & 0xFFFFFFFF));
        emit32(static_cast<uint32_t>((value >> 32) & 0xFFFFFFFF));
    }

    size_t size() const { return size_; }
    const uint8_t* data() const { return data_; }
    uint8_t* data() { return data_; }

    void patch32(size_t offset, uint32_t value) {
        if (offset > size_ || size_ - offset < 4) {
            throw std::out_of_range("CodeBuffer patch32 out of range");
        }
        data_[offset] = static_cast<uint8_t>(value & 0xFF);
        data_[offset + 1] = static_cast<uint8_t>((value >> 8) & 0xFF);
        data_[offset + 2] = static_cast<uint8_t>((value >> 16) & 0xFF);
        data_[offset + 3] = static_cast<uint8_t>((value >> 24) & 0xFF);
    }

    void patch64(size_t offset, uint64_t value) {
        if (offset > size_ || size_ - offset < 8) {
            throw std::out_of_range("CodeBuffer patch64 out of range");
        }
        patch32(offset, static_cast<uint32_t>(value & 0xFFFFFFFFULL));
        patch32(offset + 4, static_cast<uint32_t>((value >> 32) & 0xFFFFFFFFULL));
    }

    void patch8(size_t offset, uint8_t value) {
        if (offset >= size_) {
            throw std::out_of_range("CodeBuffer patch8 out of range");
        }
        data_[offset] = value;
    }

    size_t getOffset() const { return size_; }

private:
    void grow(size_t extra) {
        size_t needed = size_ + extra;
        size_t newCap = cap_ == 0 ? 4096 : cap_ * 2;
        while (newCap < needed) newCap *= 2;
        void* resized = std::realloc(data_, newCap);
        if (!resized) throw std::bad_alloc();
        data_ = static_cast<uint8_t*>(resized);
        cap_ = newCap;
    }
    void copyFrom(const CodeBuffer& other) {
        if (other.size_ == 0) return;
        data_ = static_cast<uint8_t*>(std::malloc(other.size_));
        if (!data_) throw std::bad_alloc();
        std::memcpy(data_, other.data_, other.size_);
        size_ = other.size_;
        cap_ = other.size_;
    }

    uint8_t* data_ = nullptr;
    size_t size_ = 0;
    size_t cap_ = 0;
};

/**
 * Linux x86-64 native code generator.
 */
class CodeGenerator {
public:
    CodeGenerator() = default;

    /**
     * Generate code for an IR function.
     */
    void generate(const IRFunction& func);

    /**
     * Get generated code buffer.
     */
    CodeBuffer& getCode() { return buffer; }
    const CodeBuffer& getCode() const { return buffer; }

    // Linux x86-64 instruction emission helpers
    void emitPush(X64Reg reg);
    void emitPop(X64Reg reg);
    void emitMov(X64Reg dst, X64Reg src);
    void emitMovImm64(X64Reg dst, int64_t imm);
    void emitMovImm32(X64Reg dst, int32_t imm);
    void emitAdd(X64Reg dst, X64Reg src);
    void emitSub(X64Reg dst, X64Reg src);
    void emitMul(X64Reg src);
    void emitDiv(X64Reg src);
    void emitNeg(X64Reg reg);
    void emitCmp(X64Reg a, X64Reg b);
    void emitTest(X64Reg a, X64Reg b);
    void emitJmp(int32_t offset);
    void emitJe(int32_t offset);
    void emitJne(int32_t offset);
    void emitJl(int32_t offset);
    void emitJle(int32_t offset);
    void emitJg(int32_t offset);
    void emitJge(int32_t offset);
    void emitCall(X64Reg reg);
    void emitCallRel(int32_t offset);
    void emitRet();
    void emitNop();

    // REX prefix helpers
    void emitRex(bool w, bool r, bool x, bool b);

private:
    CodeBuffer buffer;
    std::unordered_map<std::string, size_t> labels;
    std::vector<std::pair<size_t, std::string>> patchPoints;
};

/**
 * Executable memory manager for JIT code.
 */
class ExecutableMemory {
public:
    ExecutableMemory(size_t size);
    ~ExecutableMemory();

    ExecutableMemory(const ExecutableMemory&) = delete;
    ExecutableMemory& operator=(const ExecutableMemory&) = delete;

    void* getBase() const { return memory; }
    size_t getSize() const { return size; }

    bool write(const uint8_t* data, size_t dataSize);
    bool makeExecutable();
    bool isExecutable() const { return executable; }

    template<typename FuncPtr>
    FuncPtr getFunction(size_t offset = 0) const {
        return reinterpret_cast<FuncPtr>(static_cast<uint8_t*>(memory) + offset);
    }

private:
    void* memory;
    size_t size;
    bool executable = false;
    size_t usedSize = 0;
    size_t protectedSize = 0;
};

} // namespace nevaarize

#endif // NEVAARIZE_CODEGEN_HPP
