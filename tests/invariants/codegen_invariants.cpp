#include "codeGen.hpp"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>

using nevaarize::CodeBuffer;
using nevaarize::ExecutableMemory;

namespace {
int checks = 0;
int failures = 0;

void check(bool condition, const char* label) {
    checks++;
    if (!condition) {
        failures++;
        std::printf("[FAIL] %s\n", label);
    }
}
} // namespace

int main() {
    CodeBuffer buffer;
    bool patch32Threw = false;
    try {
        buffer.patch32(0, 0x12345678u);
    } catch (const std::out_of_range&) {
        patch32Threw = true;
    }
    check(patch32Threw, "CodeBuffer patch32 rejects empty-buffer writes");

    buffer.emit8(0x90);
    buffer.emit8(0x90);
    buffer.emit8(0x90);
    buffer.emit8(0x90);
    buffer.patch32(0, 0xA1B2C3D4u);
    check(buffer.data()[0] == 0xD4 && buffer.data()[1] == 0xC3 &&
          buffer.data()[2] == 0xB2 && buffer.data()[3] == 0xA1,
          "CodeBuffer patch32 writes in-range bytes");

    bool patch64Threw = false;
    try {
        buffer.patch64(0, 0x1122334455667788ull);
    } catch (const std::out_of_range&) {
        patch64Threw = true;
    }
    check(patch64Threw, "CodeBuffer patch64 rejects truncated writes");

    bool patch8Threw = false;
    try {
        buffer.patch8(4, 0x90);
    } catch (const std::out_of_range&) {
        patch8Threw = true;
    }
    check(patch8Threw, "CodeBuffer patch8 rejects out-of-range writes");

    ExecutableMemory memory(4096);
    check(!memory.write(nullptr, 0), "ExecutableMemory rejects empty writes");
    const uint8_t code[] = {0xB8, 0x2A, 0x00, 0x00, 0x00, 0xC3}; // mov eax, 42; ret
    check(memory.write(code, sizeof(code)), "ExecutableMemory writes code");
    check(!memory.isExecutable(), "ExecutableMemory is writable but not executable before mprotect");
    check(memory.makeExecutable(), "ExecutableMemory switches mapping to RX");
    check(memory.isExecutable(), "ExecutableMemory records executable state");
    auto fn = memory.getFunction<int (*)()>();
    check(fn != nullptr && fn() == 42, "ExecutableMemory executes emitted x86-64 code");

    ExecutableMemory growable(16);
    const uint8_t payload[128] = {0};
    check(growable.write(payload, sizeof(payload)), "ExecutableMemory grows mapping for larger image");
    check(growable.getSize() >= sizeof(payload), "ExecutableMemory reported size covers grown image");
    check(growable.makeExecutable() && growable.isExecutable(), "ExecutableMemory grown mapping is executable");

    if (failures == 0) {
        std::printf("[PASS] codegen invariants: %d/%d checks\n", checks, checks);
        return 0;
    }
    std::printf("[FAIL] codegen invariants: %d/%d checks failed\n", failures, checks);
    return 1;
}
