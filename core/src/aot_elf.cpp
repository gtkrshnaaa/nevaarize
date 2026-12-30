/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * aot_elf.cpp - Direct Linux x86-64 static ELF64 writer, minimal syscall
 * runtime stubs, and Tier 2 standalone self-bundle footer helpers.
 */

#include "aot_elf.hpp"

#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace nevaarize {
namespace aot {

namespace {

constexpr char kBundleMagic[8] = {'N', 'V', 'B', '1', 'A', 'O', 'T', '\0'};
constexpr size_t kBundleFooterSize = 24; // payloadSize(8) + fnv1a64(8) + magic(8)

void appendU16(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void appendU32(std::vector<uint8_t>& buf, uint32_t v) {
    for (int i = 0; i < 4; ++i) buf.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
}

void appendU64(std::vector<uint8_t>& buf, uint64_t v) {
    for (int i = 0; i < 8; ++i) buf.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
}

bool writeAllFd(int fd, const void* data, size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = ::write(fd, p + sent, len - sent);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool atomicWriteExec(const std::string& path, const std::vector<uint8_t>& bytes, std::string& err) {
    std::string tmp = path + ".nva.tmp";
    int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
    if (fd < 0) {
        err = "Failed to open output file for writing: " + path;
        return false;
    }
    bool ok = writeAllFd(fd, bytes.data(), bytes.size());
    if (::close(fd) != 0) ok = false;
    if (!ok) {
        ::unlink(tmp.c_str());
        err = "Failed while writing output binary: " + path;
        return false;
    }
    if (::chmod(tmp.c_str(), 0755) != 0 || ::rename(tmp.c_str(), path.c_str()) != 0) {
        ::unlink(tmp.c_str());
        err = "Failed to finalize executable binary: " + path;
        return false;
    }
    return true;
}

} // namespace

uint64_t fnv1a64(const char* data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint8_t>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

bool writeStaticElf64Image(const std::string& outputPath,
                           const std::vector<uint8_t>& code,
                           const std::vector<uint8_t>& rodata,
                           size_t entryOffsetInCode,
                           std::string& errorOut) {
    if (code.empty() || entryOffsetInCode >= code.size()) {
        errorOut = "Invalid AOT code segment or entry offset";
        return false;
    }
    std::vector<uint8_t> img;
    img.reserve(static_cast<size_t>(kElfCodeOffset) + code.size() + rodata.size() + 64);

    // ELF64 header (64 bytes)
    img.push_back(0x7F); img.push_back('E'); img.push_back('L'); img.push_back('F');
    img.push_back(2); // ELFCLASS64
    img.push_back(1); // ELFDATA2LSB
    img.push_back(1); // EV_CURRENT
    img.push_back(0); // ELFOSABI_NONE (Linux System V)
    for (int i = 0; i < 8; ++i) img.push_back(0);
    appendU16(img, 2); // ET_EXEC
    appendU16(img, 62); // EM_X86_64
    appendU32(img, 1); // EV_CURRENT
    appendU64(img, kElfBaseAddr + kElfCodeOffset + entryOffsetInCode); // e_entry
    appendU64(img, kElfHeaderSize); // e_phoff
    appendU64(img, 0); // e_shoff
    appendU32(img, 0); // e_flags
    appendU16(img, static_cast<uint16_t>(kElfHeaderSize));
    appendU16(img, static_cast<uint16_t>(kElfPhdrSize));
    appendU16(img, 2); // e_phnum (PT_LOAD RX + PT_LOAD RW BSS)
    appendU16(img, 0);
    appendU16(img, 0);
    appendU16(img, 0);

    size_t totalSize = static_cast<size_t>(kElfCodeOffset) + code.size() + rodata.size();

    // PT_LOAD program header 1 (56 bytes): headers + code + rodata (PF_R | PF_X)
    appendU32(img, 1); // PT_LOAD
    appendU32(img, 5); // PF_R | PF_X
    appendU64(img, 0); // p_offset
    appendU64(img, kElfBaseAddr); // p_vaddr
    appendU64(img, kElfBaseAddr); // p_paddr
    appendU64(img, totalSize); // p_filesz
    appendU64(img, totalSize); // p_memsz
    appendU64(img, 0x1000ULL); // p_align

    // PT_LOAD program header 2 (56 bytes): 16 KB zero-initialized RW BSS (0 bytes on disk)
    appendU32(img, 1); // PT_LOAD
    appendU32(img, 6); // PF_R | PF_W
    appendU64(img, 0); // p_offset
    appendU64(img, kElfBssAddr); // p_vaddr
    appendU64(img, kElfBssAddr); // p_paddr
    appendU64(img, 0); // p_filesz
    appendU64(img, 0x4000ULL); // p_memsz
    appendU64(img, 0x1000ULL); // p_align

    // Pad to page-aligned code start
    while (img.size() < static_cast<size_t>(kElfCodeOffset)) img.push_back(0);
    img.insert(img.end(), code.begin(), code.end());
    img.insert(img.end(), rodata.begin(), rodata.end());

    return atomicWriteExec(outputPath, img, errorOut);
}

bool writeStaticElf64(const std::string& outputPath,
                      const std::vector<uint8_t>& code,
                      const std::vector<uint8_t>& rodata,
                      size_t entryOffsetInCode,
                      size_t& outRodataVaddr,
                      std::string& errorOut) {
    outRodataVaddr = static_cast<size_t>(kElfBaseAddr + kElfCodeOffset) + code.size();
    return writeStaticElf64Image(outputPath, code, rodata, entryOffsetInCode, errorOut);
}

RuntimeStubs emitMinimalRuntimeStubs(CodeEmit& code) {
    RuntimeStubs stubs;

    // writeBytes(rdi=ptr, rsi=len) -> SYS_write(1, ptr, len)
    stubs.writeBytes = code.offset();
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xF2); // mov rdx, rsi
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xFE); // mov rsi, rdi
    code.emit8(0xBF); code.emit32(1);                     // mov edi, 1 (stdout)
    code.emit8(0xB8); code.emit32(1);                     // mov eax, 1 (SYS_write)
    code.emit8(0x0F); code.emit8(0x05);                   // syscall
    code.emit8(0xC3);                                     // ret

    // printNewline()
    stubs.printNewline = code.offset();
    code.emit8(0x6A); code.emit8(0x0A);                   // push 10 ('\n')
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6); // mov rsi, rsp
    code.emit8(0xBA); code.emit32(1);                     // mov edx, 1
    code.emit8(0xBF); code.emit32(1);                     // mov edi, 1
    code.emit8(0xB8); code.emit32(1);                     // mov eax, 1
    code.emit8(0x0F); code.emit8(0x05);                   // syscall
    code.emit8(0x58);                                     // pop rax
    code.emit8(0xC3);                                     // ret

    // printSpace()
    stubs.printSpace = code.offset();
    code.emit8(0x6A); code.emit8(0x20);                   // push 32 (' ')
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6); // mov rsi, rsp
    code.emit8(0xBA); code.emit32(1);                     // mov edx, 1
    code.emit8(0xBF); code.emit32(1);                     // mov edi, 1
    code.emit8(0xB8); code.emit32(1);                     // mov eax, 1
    code.emit8(0x0F); code.emit8(0x05);                   // syscall
    code.emit8(0x58);                                     // pop rax
    code.emit8(0xC3);                                     // ret

    // exitZero() -> SYS_exit(0)
    stubs.exitZero = code.offset();
    code.emit8(0x31); code.emit8(0xFF);                   // xor edi, edi
    code.emit8(0xB8); code.emit32(60);                    // mov eax, 60 (SYS_exit)
    code.emit8(0x0F); code.emit8(0x05);                   // syscall

    // printInt(rdi=int64_t) -> formats signed 64-bit integer (handles 0 and INT64_MIN) to stdout
    stubs.printInt = code.offset();
    code.emit8(0x55);                                     // push rbp
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5); // mov rbp, rsp
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(32); // sub rsp, 32
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x45); code.emit8(0xFF); // lea r8, [rbp-1]
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0xC1); // mov r9, r8
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xD2); // xor r10d, r10d
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xF8); // mov rax, rdi
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
    code.emit8(0x0F); code.emit8(0x89);                   // jns nonNeg
    size_t jNonNeg = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0xBA); code.emit32(1);   // mov r10d, 1
    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xD8); // neg rax
    code.patchRel32(jNonNeg, code.offset());
    code.emit8(0xB9); code.emit32(10);                    // mov ecx, 10
    size_t loopStart = code.offset();
    code.emit8(0x31); code.emit8(0xD2);                   // xor edx, edx
    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF1); // div rcx
    code.emit8(0x80); code.emit8(0xC2); code.emit8('0');  // add dl, '0'
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC9); // dec r9
    code.emit8(0x41); code.emit8(0x88); code.emit8(0x11); // mov [r9], dl
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
    code.emit8(0x0F); code.emit8(0x85);                   // jnz loopStart
    size_t jLoop = code.offset(); code.emit32(0);
    code.patchRel32(jLoop, loopStart);
    code.emit8(0x45); code.emit8(0x85); code.emit8(0xD2); // test r10d, r10d
    code.emit8(0x0F); code.emit8(0x84);                   // jz emit
    size_t jEmit = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC9); // dec r9
    code.emit8(0x41); code.emit8(0xC6); code.emit8(0x01); code.emit8('-'); // mov byte [r9], '-'
    code.patchRel32(jEmit, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xC2); // mov rdx, r8
    code.emit8(0x4C); code.emit8(0x29); code.emit8(0xCA); // sub rdx, r9
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xCE); // mov rsi, r9
    code.emit8(0xBF); code.emit32(1);                     // mov edi, 1
    code.emit8(0xB8); code.emit32(1);                     // mov eax, 1
    code.emit8(0x0F); code.emit8(0x05);                   // syscall
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(32); // add rsp, 32
    code.emit8(0x5D);                                     // pop rbp
    code.emit8(0xC3);                                     // ret

    // printFloat(xmm0=double) -> formats IEEE-754 double to stdout (nan, inf, -0.0, int.frac trimmed)
    stubs.printFloat = code.offset();
    code.emit8(0x55);                                     // push rbp
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5); // mov rbp, rsp
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(48); // sub rsp, 48

    // NaN check: ucomisd xmm0, xmm0; jp .nan
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x2E); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x8A);
    size_t jNan = code.offset(); code.emit32(0);

    // Sign check via GPR bits: movq rax, xmm0
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x7E); code.emit8(0xC0);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
    code.emit8(0x0F); code.emit8(0x89);                   // jns .pos
    size_t jPos = code.offset(); code.emit32(0);

    // Negative: clear sign bit, save xmm0 in [rbp-8], print '-'
    code.emit8(0x48); code.emit8(0x01); code.emit8(0xC0); // shl rax, 1 (via add rax,rax)
    code.emit8(0x48); code.emit8(0xD1); code.emit8(0xE8); // shr rax, 1
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x45); code.emit8(0xF8); // mov [rbp-8], rax
    code.emit8(0x6A); code.emit8('-');                    // push '-'
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6); // mov rsi, rsp
    code.emit8(0xBA); code.emit32(1);                     // mov edx, 1
    code.emit8(0xBF); code.emit32(1);                     // mov edi, 1
    code.emit8(0xB8); code.emit32(1);                     // mov eax, 1
    code.emit8(0x0F); code.emit8(0x05);                   // syscall
    code.emit8(0x58);                                     // pop rax
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x45); code.emit8(0xF8); // mov rax, [rbp-8]
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC0); // movq xmm0, rax

    // .pos:
    code.patchRel32(jPos, code.offset());
    // Inf check: cmp rax, 0x7FF0000000000000
    code.emit8(0x48); code.emit8(0xB9); code.emit64(0x7FF0000000000000ULL);
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
    code.emit8(0x0F); code.emit8(0x84);
    size_t jInf = code.offset(); code.emit32(0);

    // Save abs double in [rbp-8], extract intPart -> printInt
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x45); code.emit8(0xF8); // movsd [rbp-8], xmm0
    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2C); code.emit8(0xF8); // cvttsd2si rdi, xmm0
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x7D); code.emit8(0xF0); // mov [rbp-16], rdi
    code.emitRel32Call(stubs.printInt);

    // Compute frac = round((absVal - double(intPart)) * 1000000.0)
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x45); code.emit8(0xF8); // movsd xmm0, [rbp-8]
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7D); code.emit8(0xF0); // mov rdi, [rbp-16]
    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xCF); // cvtsi2sd xmm1, rdi
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0xC1); // subsd xmm0, xmm1
    code.emit8(0x48); code.emit8(0xB8); code.emit64(0x412E848000000000ULL); // 1000000.0
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC8); // movq xmm1, rax
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC1); // mulsd xmm0, xmm1
    code.emit8(0x48); code.emit8(0xB8); code.emit64(0x3FE0000000000000ULL); // 0.5
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC8); // movq xmm1, rax
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xC1); // addsd xmm0, xmm1
    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2C); code.emit8(0xC0); // cvttsd2si rax, xmm0
    // Clamp frac into [0, 999999]
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x89);
    size_t jFracOk = code.offset(); code.emit32(0);
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jFracOk, code.offset());
    code.emit8(0x48); code.emit8(0x3D); code.emit32(999999);
    code.emit8(0x0F); code.emit8(0x8E);
    size_t jFracHiOk = code.offset(); code.emit32(0);
    code.emit8(0xB8); code.emit32(999999);
    code.patchRel32(jFracHiOk, code.offset());

    // Format 6 digits into [rbp-31 .. rbp-26], '.' at [rbp-32]
    code.emit8(0xC6); code.emit8(0x45); code.emit8(0xE0); code.emit8('.'); // mov byte [rbp-32], '.'
    code.emit8(0xB9); code.emit32(10);                                     // mov ecx, 10
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x45); code.emit8(0xE6); // lea r8, [rbp-26]
    code.emit8(0x41); code.emit8(0xB9); code.emit32(6);                    // mov r9d, 6
    size_t fLoop = code.offset();
    code.emit8(0x31); code.emit8(0xD2);                                     // xor edx, edx
    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF1);                   // div rcx
    code.emit8(0x80); code.emit8(0xC2); code.emit8('0');                    // add dl, '0'
    code.emit8(0x41); code.emit8(0x88); code.emit8(0x10);                   // mov [r8], dl
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC8);                   // dec r8
    code.emit8(0x41); code.emit8(0xFF); code.emit8(0xC9);                   // dec r9d
    code.emit8(0x0F); code.emit8(0x85);
    size_t jFLoop = code.offset(); code.emit32(0);
    code.patchRel32(jFLoop, fLoop);

    // Trim trailing zeros, keeping at least 1 fractional digit (len in [2..7])
    code.emit8(0xBA); code.emit32(7);                                       // mov edx, 7 ('.' + 6 digits)
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x45); code.emit8(0xE6); // lea r8, [rbp-26]
    size_t trimLoop = code.offset();
    code.emit8(0x83); code.emit8(0xFA); code.emit8(2);                      // cmp edx, 2
    code.emit8(0x0F); code.emit8(0x8E);
    size_t jTrimDone = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x80); code.emit8(0x38); code.emit8('0');  // cmp byte [r8], '0'
    code.emit8(0x0F); code.emit8(0x85);
    size_t jTrimDone2 = code.offset(); code.emit32(0);
    code.emit8(0xFF); code.emit8(0xCA);                                     // dec edx
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC8);                   // dec r8
    code.emit8(0xE9);
    size_t jTrimBack = code.offset(); code.emit32(0);
    code.patchRel32(jTrimBack, trimLoop);
    code.patchRel32(jTrimDone, code.offset());
    code.patchRel32(jTrimDone2, code.offset());

    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x75); code.emit8(0xE0); // lea rsi, [rbp-32]
    code.emit8(0xBF); code.emit32(1);                                       // mov edi, 1
    code.emit8(0xB8); code.emit32(1);                                       // mov eax, 1
    code.emit8(0x0F); code.emit8(0x05);                                     // syscall
    code.emit8(0xE9);
    size_t jFEnd = code.offset(); code.emit32(0);

    // .nan: print "nan"
    code.patchRel32(jNan, code.offset());
    code.emit8(0x68); code.emit8('n'); code.emit8('a'); code.emit8('n'); code.emit8(0); // push "nan\0"
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(3);
    code.emit8(0xBF); code.emit32(1);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x58);
    code.emit8(0xE9);
    size_t jFEnd2 = code.offset(); code.emit32(0);

    // .inf: print "inf"
    code.patchRel32(jInf, code.offset());
    code.emit8(0x68); code.emit8('i'); code.emit8('n'); code.emit8('f'); code.emit8(0); // push "inf\0"
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(3);
    code.emit8(0xBF); code.emit32(1);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x58);

    code.patchRel32(jFEnd, code.offset());
    code.patchRel32(jFEnd2, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(48); // add rsp, 48
    code.emit8(0x5D);                                                       // pop rbp
    code.emit8(0xC3);                                                       // ret

    // allocBytes(rdi=size) -> rax=ptr (16-byte aligned bump allocator backed by SYS_mmap)
    stubs.allocBytes = code.offset();
    // rdi = (rdi + 15) & ~15; if rdi == 0 rdi = 16
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC7); code.emit8(15);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xE7); code.emit8(0xF0);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x85);
    size_t jSzNz = code.offset(); code.emit32(0);
    code.emit8(0xBF); code.emit32(16);
    code.patchRel32(jSzNz, code.offset());
    // Load &heapCur into r11
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr); // mov r11, kElfBssAddr
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x03);         // mov rax, [r11] (cur)
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4B); code.emit8(8); // mov rcx, [r11+8] (end)
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x14); code.emit8(0x38); // lea rdx, [rax+rdi]
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xCA);         // cmp rdx, rcx
    code.emit8(0x0F); code.emit8(0x87);                           // ja .grow
    size_t jGrow = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x13);         // mov [r11], rdx
    code.emit8(0xC3);                                             // ret
    // .grow:
    code.patchRel32(jGrow, code.offset());
    code.emit8(0x57);                                             // push rdi (req size)
    // rsi = max(rdi, 1 << 20)
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xFE);         // mov rsi, rdi
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xFE); code.emit32(1u << 20); // cmp rsi, 1MB
    code.emit8(0x0F); code.emit8(0x83);                           // jae .lenOk
    size_t jLenOk = code.offset(); code.emit32(0);
    code.emit8(0xBE); code.emit32(1u << 20);                      // mov esi, 1MB
    code.patchRel32(jLenOk, code.offset());
    code.emit8(0x56);                                             // push rsi (chunk size)
    code.emit8(0x31); code.emit8(0xFF);                           // xor edi, edi (addr=0)
    code.emit8(0xBA); code.emit32(3);                             // mov edx, PROT_READ|PROT_WRITE
    code.emit8(0x41); code.emit8(0xBA); code.emit32(0x22);        // mov r10d, MAP_PRIVATE|MAP_ANON
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0xC0); code.emit32(0xFFFFFFFFu); // mov r8, -1
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xC9);         // xor r9d, r9d
    code.emit8(0xB8); code.emit32(9);                             // mov eax, SYS_mmap
    code.emit8(0x0F); code.emit8(0x05);                           // syscall
    code.emit8(0x5E);                                             // pop rsi (chunk size)
    code.emit8(0x5F);                                             // pop rdi (req size)
    // Check mmap failure (rax < 0 -> exit 1)
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x89);
    size_t jMapOk = code.offset(); code.emit32(0);
    code.emit8(0xBF); code.emit32(1);
    code.emit8(0xB8); code.emit32(60);
    code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jMapOk, code.offset());
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr); // mov r11, kElfBssAddr
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x0C); code.emit8(0x30); // lea rcx, [rax+rsi] (end)
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x4B); code.emit8(8); // mov [r11+8], rcx
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x14); code.emit8(0x38); // lea rdx, [rax+rdi] (new cur)
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x13);         // mov [r11], rdx
    code.emit8(0xC3);                                             // ret

    // ptrAlloc() -> rax=16B owned cell from userspace freelist (kElfBssAddr + 0x2080) or bump slab
    // Cell layout: [0]=payload qword, [8]=next freelist link (when free)
    stubs.ptrAlloc = code.offset();
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2080ULL); // r11 = &freeHead
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x03);                     // rax = freeHead
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);                     // test rax, rax
    code.emit8(0x0F); code.emit8(0x84); size_t jPaMiss = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x48); code.emit8(8);      // rcx = [rax+8] (next)
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x0B);                     // freeHead = next
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x00); code.emit32(0);     // [rax] = 0
    code.emit8(0xC3);
    code.patchRel32(jPaMiss, code.offset());
    code.emit8(0xBF); code.emit32(16);
    code.emit8(0xE9); size_t jPaTail = code.offset(); code.emit32(0);
    code.patchRel32(jPaTail, stubs.allocBytes);

    // ptrFree(rdi=cell) -> push cell onto userspace freelist (O(1), zero syscall)
    stubs.ptrFree = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);                     // test rdi, rdi
    code.emit8(0x0F); code.emit8(0x84); size_t jPfNull = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2080ULL); // r11 = &freeHead
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x03);                     // rax = freeHead
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x47); code.emit8(8);      // [rdi+8] = old head
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x3B);                     // freeHead = rdi
    code.patchRel32(jPfNull, code.offset());
    code.emit8(0xC3);

    // printStr(rdi=StrObj*) -> SYS_write(1, s->ptr, s->len)
    stubs.printStr = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x77); code.emit8(8); // mov rsi, [rdi+8] (len)
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3F);                // mov rdi, [rdi]   (ptr)
    code.emit8(0xE9);
    size_t jPrintStrTail = code.offset(); code.emit32(0);
    code.patchRel32(jPrintStrTail, stubs.writeBytes);

    // printAny(rdi=tagged flag value: (int<<1), (StrObj*<<1)|1)
    stubs.printAny = code.offset();
    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xC7); code.emit32(1); // test rdi, 1
    code.emit8(0x0F); code.emit8(0x84);
    size_t jPaInt = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xD1); code.emit8(0xEF); // shr rdi, 1
    code.emitRel32Call(stubs.printStr);
    code.emit8(0xC3);
    code.patchRel32(jPaInt, code.offset());
    code.emit8(0x48); code.emit8(0xD1); code.emit8(0xFF); // sar rdi, 1
    code.emitRel32Call(stubs.printInt);
    code.emit8(0xC3);

    // strConcat(rdi=StrObj* a, rsi=StrObj* b) -> rax=StrObj*
    stubs.strConcat = code.offset();
    code.emit8(0x55);                                             // push rbp
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);         // mov rbp, rsp
    code.emit8(0x41); code.emit8(0x54);                           // push r12
    code.emit8(0x41); code.emit8(0x55);                           // push r13
    code.emit8(0x41); code.emit8(0x56);                           // push r14
    code.emit8(0x41); code.emit8(0x57);                           // push r15
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC);         // mov r12, rdi (a)
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5);         // mov r13, rsi (b)
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x7C); code.emit8(0x24); code.emit8(8); // rdi = a->len
    code.emit8(0x49); code.emit8(0x03); code.emit8(0x7D); code.emit8(8); // add rdi, b->len
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFE);         // mov r14, rdi (totalLen)
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC7); code.emit8(16); // + 16 header
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7);         // mov r15, rax (out StrObj*)
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x48); code.emit8(16); // lea rcx, [rax+16] (data)
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x0F);         // mov [r15], rcx (ptr)
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x77); code.emit8(8); // mov [r15+8], r14 (len)
    // Copy a bytes
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24); // mov rsi, [r12] (a->ptr)
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xCF);         // mov rdi, rcx (dst)
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(8); // mov rcx, [r12+8] (a->len)
    code.emit8(0xF3); code.emit8(0xA4);                           // rep movsb
    // Copy b bytes (rdi already at dst + a->len)
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x75); code.emit8(0); // mov rsi, [r13] (b->ptr)
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4D); code.emit8(8); // mov rcx, [r13+8] (b->len)
    code.emit8(0xF3); code.emit8(0xA4);                           // rep movsb
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF8);         // mov rax, r15
    code.emit8(0x41); code.emit8(0x5F);                           // pop r15
    code.emit8(0x41); code.emit8(0x5E);                           // pop r14
    code.emit8(0x41); code.emit8(0x5D);                           // pop r13
    code.emit8(0x41); code.emit8(0x5C);                           // pop r12
    code.emit8(0x5D);                                             // pop rbp
    code.emit8(0xC3);                                             // ret

    // strEq(rdi=StrObj* a, rsi=StrObj* b) -> rax=0/1
    stubs.strEq = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x4F); code.emit8(8); // mov rcx, [rdi+8]
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x4E); code.emit8(8); // cmp rcx, [rsi+8]
    code.emit8(0x0F); code.emit8(0x85);
    size_t jStrNeq1 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3F);                // mov rdi, [rdi]
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x36);                // mov rsi, [rsi]
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);                // test rcx, rcx
    code.emit8(0x0F); code.emit8(0x84);
    size_t jStrEqYes = code.offset(); code.emit32(0);
    code.emit8(0xF3); code.emit8(0xA6);                                  // repe cmpsb
    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0);                // sete al
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);                // movzx eax, al
    code.emit8(0xC3);
    code.patchRel32(jStrEqYes, code.offset());
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xC3);
    code.patchRel32(jStrNeq1, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xC3);

    // strCharAt(rdi=StrObj* s, rsi=idx) -> rax=StrObj* (1-byte slice, empty if out of range)
    stubs.strCharAt = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = s
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = idx
    code.emit8(0xBF); code.emit32(32);                    // alloc 32 bytes (header + char)
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x48); code.emit8(16); // rcx = rax + 16
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x08);                 // [rax] = rcx
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xED);                 // test r13, r13
    code.emit8(0x0F); code.emit8(0x88);
    size_t jChEmpty1 = code.offset(); code.emit32(0);
    code.emit8(0x4D); code.emit8(0x3B); code.emit8(0x6C); code.emit8(0x24); code.emit8(8); // cmp r13, [r12+8]
    code.emit8(0x0F); code.emit8(0x83);
    size_t jChEmpty2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x14); code.emit8(0x24); // mov rdx, [r12]
    code.emit8(0x42); code.emit8(0x8A); code.emit8(0x14); code.emit8(0x2A); // mov dl, [rdx+r13]
    code.emit8(0x88); code.emit8(0x11);                                     // mov [rcx], dl
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x40); code.emit8(8); code.emit32(1); // [rax+8] = 1
    code.emit8(0xE9);
    size_t jChDone = code.offset(); code.emit32(0);
    code.patchRel32(jChEmpty1, code.offset());
    code.patchRel32(jChEmpty2, code.offset());
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x40); code.emit8(8); code.emit32(0); // [rax+8] = 0
    code.patchRel32(jChDone, code.offset());
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // arrAlloc(rdi=len) -> rax=ArrObj* {len, cap, dataPtr}
    stubs.arrAlloc = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = len
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFD); // r13 = cap = max(len, 8)
    code.emit8(0x49); code.emit8(0x83); code.emit8(0xFD); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83);
    size_t jCapOk = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0xBD); code.emit32(8);
    code.patchRel32(jCapOk, code.offset());
    code.emit8(0xBF); code.emit32(24);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6); // r14 = ArrObj*
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF); // rdi = cap * 9 (qword data[cap] + uint8_t kinds[cap])
    code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE7); code.emit8(3);
    code.emit8(0x4C); code.emit8(0x01); code.emit8(0xEF);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x26);                 // [r14] = len
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x6E); code.emit8(8);  // [r14+8] = cap
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x46); code.emit8(16); // [r14+16] = dataPtr
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF0);                 // rax = r14
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // arrPush(rdi=ArrObj*, rsi=val) -> rax=ArrObj*
    stubs.arrPush = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = arr
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = val
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x04); code.emit8(0x24); // rax = len
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(8); // rcx = rawCap (elemKind in bits 56..63)
    code.emit8(0x48); code.emit8(0xBA); code.emit64(0x00FFFFFFFFFFFFFFull);
    code.emit8(0x48); code.emit8(0x21); code.emit8(0xD1);                 // rcx = cap only
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);                 // cmp len, cap
    code.emit8(0x0F); code.emit8(0x82);                                   // jb .store
    size_t jNoGrow = code.offset(); code.emit32(0);
    // Grow cap = cap * 2 (or 8 if 0), preserving top byte tag
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(8); // rcx = rawCap
    code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE9); code.emit8(56); // rcx = tagByte
    code.emit8(0x51);                                                     // push tagByte
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(8); // rcx = rawCap
    code.emit8(0x48); code.emit8(0xBA); code.emit64(0x00FFFFFFFFFFFFFFull);
    code.emit8(0x48); code.emit8(0x21); code.emit8(0xD1);                 // rcx = cap only
    code.emit8(0x48); code.emit8(0x01); code.emit8(0xC9);                 // rcx *= 2
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x85);
    size_t jGCapOk = code.offset(); code.emit32(0);
    code.emit8(0xB9); code.emit32(8);
    code.patchRel32(jGCapOk, code.offset());
    code.emit8(0x51);                                                     // push newCap
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xCF);                 // rdi = newCap * 9
    code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE7); code.emit8(3);
    code.emit8(0x48); code.emit8(0x01); code.emit8(0xCF);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x59);                                                     // pop newCap
    code.emit8(0x5A);                                                     // pop tagByte
    code.emit8(0x52);                                                     // push tagByte
    code.emit8(0x51);                                                     // push newCap
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(8);  // r8 = oldRawCap
    code.emit8(0x48); code.emit8(0xBA); code.emit64(0x00FFFFFFFFFFFFFFull);
    code.emit8(0x49); code.emit8(0x21); code.emit8(0xD0);                                   // r8 = oldCap
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(16); // r9 = oldData
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);                                   // rdi = newData
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xCE);                                   // rsi = oldData
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);                 // rcx = len (qwords)
    code.emit8(0xF3); code.emit8(0x48); code.emit8(0xA5);                                   // rep movsq
    code.emit8(0x59);                                                                       // pop newCap
    code.emit8(0x5A);                                                                       // pop tagByte
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xFA); code.emit32(0xFE);                // cmp tagByte, 0xFE
    code.emit8(0x0F); code.emit8(0x85); size_t jNoKindCopy = code.offset(); code.emit32(0);
    code.emit8(0x51);                                                                       // push newCap
    code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE1); code.emit8(3);                    // rcx = newCap * 8
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x3C); code.emit8(0x08);                 // rdi = newData + newCap*8
    code.emit8(0x49); code.emit8(0xC1); code.emit8(0xE0); code.emit8(3);                    // r8 = oldCap * 8
    code.emit8(0x4B); code.emit8(0x8D); code.emit8(0x34); code.emit8(0x01);                 // rsi = oldData + oldCap*8
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);                 // rcx = len (bytes)
    code.emit8(0xF3); code.emit8(0xA4);                                                     // rep movsb
    code.emit8(0x59);                                                                       // pop newCap
    code.patchRel32(jNoKindCopy, code.offset());
    code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE2); code.emit8(56);                   // tagByte <<= 56
    code.emit8(0x48); code.emit8(0x09); code.emit8(0xD1);                                   // rcx = newCap | (tagByte << 56)
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x4C); code.emit8(0x24); code.emit8(8);  // arr->cap = taggedCap
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // arr->data = newData
    code.patchRel32(jNoGrow, code.offset());
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x04); code.emit8(0x24);                 // rax = len
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(16); // rdx = data
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x2C); code.emit8(0xC2);                 // data[len] = r13
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);                                   // inc rax
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x04); code.emit8(0x24);                 // arr->len = len+1
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);                                   // return arr
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // printArr(rdi=ArrObj*, rsi=elemKind: 0=int, 1=float, 2=str)
    stubs.printArr = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = arr
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = elemKind
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xF6); // r14 = i = 0
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0x24); // r15 = len
    // print '['
    code.emit8(0x6A); code.emit8('[');
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(1);
    code.emit8(0xBF); code.emit32(1);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x58);
    size_t arrLoop = code.offset();
    code.emit8(0x4D); code.emit8(0x39); code.emit8(0xFE); // cmp r14, r15
    code.emit8(0x0F); code.emit8(0x83);
    size_t jArrDone = code.offset(); code.emit32(0);
    // if i > 0 print ", "
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x84);
    size_t jNoComma = code.offset(); code.emit32(0);
    code.emit8(0x66); code.emit8(0x68); code.emit8(','); code.emit8(' '); // push ", " (2 bytes)
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(2);
    code.emit8(0xBF); code.emit32(1);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x66); code.emit8(0x58);
    code.patchRel32(jNoComma, code.offset());
    // Load elem = data[i] into rax
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // rax = dataPtr
    code.emit8(0x4A); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0xF0);                 // rdi = [rax+r14*8]
    code.emit8(0x49); code.emit8(0x83); code.emit8(0xFD); code.emit8(1);                    // float?
    code.emit8(0x0F); code.emit8(0x84);
    size_t jArrFlt = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x83); code.emit8(0xFD); code.emit8(2);                    // str?
    code.emit8(0x0F); code.emit8(0x84);
    size_t jArrStr = code.offset(); code.emit32(0);
    code.emitRel32Call(stubs.printInt);
    code.emit8(0xE9);
    size_t jArrNext1 = code.offset(); code.emit32(0);
    code.patchRel32(jArrFlt, code.offset());
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC7); // movq xmm0, rdi
    code.emitRel32Call(stubs.printFloat);
    code.emit8(0xE9);
    size_t jArrNext2 = code.offset(); code.emit32(0);
    code.patchRel32(jArrStr, code.offset());
    code.emitRel32Call(stubs.printStr);
    code.patchRel32(jArrNext1, code.offset());
    code.patchRel32(jArrNext2, code.offset());
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6); // inc r14
    code.emit8(0xE9);
    size_t jArrBack = code.offset(); code.emit32(0);
    code.patchRel32(jArrBack, arrLoop);
    code.patchRel32(jArrDone, code.offset());
    // print ']'
    code.emit8(0x6A); code.emit8(']');
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(1);
    code.emit8(0xBF); code.emit32(1);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x58);
    code.emit8(0x41); code.emit8(0x5F);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // mapAlloc() -> rax=MapObj* {len, cap, entriesPtr} (Entry = 24 bytes: key, val, isStrKey)
    stubs.mapAlloc = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0xBF); code.emit32(24);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = MapObj*
    code.emit8(0xBF); code.emit32(16 * 24);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0x04); code.emit8(0x24); code.emit32(0);  // len = 0
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0x44); code.emit8(0x24); code.emit8(8); code.emit32(16); // cap = 16
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // entriesPtr = rax
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // mapSet(rdi=MapObj*, rsi=key, rdx=val, rcx=isStrKey)
    stubs.mapSet = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = map
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = key
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xD6); // r14 = val
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xCF); // r15 = isStrKey
    code.emit8(0x31); code.emit8(0xDB);                   // rbx = i = 0
    size_t msLoop = code.offset();
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x1C); code.emit8(0x24); // cmp rbx, map->len
    code.emit8(0x0F); code.emit8(0x83);
    size_t jMsInsert = code.offset(); code.emit32(0);
    // entryPtr = entries + i * 24 -> rax
    code.emit8(0x48); code.emit8(0x6B); code.emit8(0xC3); code.emit8(24);
    code.emit8(0x49); code.emit8(0x03); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    // if (isStrKey & 1) != (entry->isStrKey & 1) continue
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x48); code.emit8(16); // rcx = entry->isStrKey (with optional valKind in bits 8..15)
    code.emit8(0x4C); code.emit8(0x31); code.emit8(0xF9);                 // xor rcx, r15
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xE1); code.emit8(1);  // rcx &= 1
    code.emit8(0x0F); code.emit8(0x85);
    size_t jMsNext1 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xF7); code.emit8(0xC7); code.emit32(1); // test r15, 1
    code.emit8(0x0F); code.emit8(0x85);
    size_t jMsStr = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x3B); code.emit8(0x28); // cmp r13, [rax]
    code.emit8(0x0F); code.emit8(0x84);
    size_t jMsFound1 = code.offset(); code.emit32(0);
    code.emit8(0xE9);
    size_t jMsNext2 = code.offset(); code.emit32(0);
    code.patchRel32(jMsStr, code.offset());
    code.emit8(0x50);                                     // push entryPtr
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x38); // rdi = entry->key
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE); // rsi = r13 (key)
    code.emitRel32Call(stubs.strEq);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC1); // rcx = eq
    code.emit8(0x58);                                     // pop entryPtr
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x85);
    size_t jMsFound2 = code.offset(); code.emit32(0);
    code.patchRel32(jMsNext1, code.offset());
    code.patchRel32(jMsNext2, code.offset());
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3); // inc rbx
    code.emit8(0xE9);
    size_t jMsBack = code.offset(); code.emit32(0);
    code.patchRel32(jMsBack, msLoop);
    // Found: update [rax+8] = r14 and [rax+16] = r15 (refresh valKind tag)
    code.patchRel32(jMsFound1, code.offset());
    code.patchRel32(jMsFound2, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x70); code.emit8(8);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x78); code.emit8(16);
    code.emit8(0xE9);
    size_t jMsDone1 = code.offset(); code.emit32(0);
    // Insert: grow if len == cap
    code.patchRel32(jMsInsert, code.offset());
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x04); code.emit8(0x24); // rax = len
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x82);
    size_t jMsNoGrow = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(8); // cap
    code.emit8(0x48); code.emit8(0x01); code.emit8(0xC9); // newCap = cap * 2
    code.emit8(0x51);
    code.emit8(0x48); code.emit8(0x6B); code.emit8(0xF9); code.emit8(24); // rdi = newCap * 24
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x59); // rcx = newCap
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x4C); code.emit8(0x24); code.emit8(8);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = newEntries
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x74); code.emit8(0x24); code.emit8(16); // rsi = oldEntries
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // map->entries = newEntries
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24); // len
    code.emit8(0x48); code.emit8(0x6B); code.emit8(0xC9); code.emit8(24);   // len * 24 bytes
    code.emit8(0xF3); code.emit8(0xA4);                                     // rep movsb
    code.patchRel32(jMsNoGrow, code.offset());
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x1C); code.emit8(0x24); // rbx = len
    code.emit8(0x48); code.emit8(0x6B); code.emit8(0xC3); code.emit8(24);   // rax = len * 24
    code.emit8(0x49); code.emit8(0x03); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // rax += map->entries
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x28);                   // [rax] = key
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x70); code.emit8(8);    // [rax+8] = val
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x78); code.emit8(16);   // [rax+16] = isStrKey
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x1C); code.emit8(0x24); // map->len = len + 1
    code.patchRel32(jMsDone1, code.offset());
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // mapGet(rdi=MapObj*, rsi=key, rdx=isStrKey) -> rax=val (0 if missing)
    stubs.mapGet = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x53);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = map
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = key
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xD6); // r14 = isStrKey
    code.emit8(0x31); code.emit8(0xDB);                   // rbx = i = 0
    size_t mgLoop = code.offset();
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x1C); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0x83);
    size_t jMgMiss = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x6B); code.emit8(0xC3); code.emit8(24);
    code.emit8(0x49); code.emit8(0x03); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x48); code.emit8(16); // rcx = entry->isStrKey (mask bit 0)
    code.emit8(0x4C); code.emit8(0x31); code.emit8(0xF1);                 // xor rcx, r14
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xE1); code.emit8(1);  // rcx &= 1
    code.emit8(0x0F); code.emit8(0x85);
    size_t jMgNext1 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xF7); code.emit8(0xC6); code.emit32(1); // test r14, 1
    code.emit8(0x0F); code.emit8(0x85);
    size_t jMgStr = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x3B); code.emit8(0x28);
    code.emit8(0x0F); code.emit8(0x84);
    size_t jMgFound1 = code.offset(); code.emit32(0);
    code.emit8(0xE9);
    size_t jMgNext2 = code.offset(); code.emit32(0);
    code.patchRel32(jMgStr, code.offset());
    code.emit8(0x50);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x38);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE);
    code.emitRel32Call(stubs.strEq);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC1);
    code.emit8(0x58);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x85);
    size_t jMgFound2 = code.offset(); code.emit32(0);
    code.patchRel32(jMgNext1, code.offset());
    code.patchRel32(jMgNext2, code.offset());
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9);
    size_t jMgBack = code.offset(); code.emit32(0);
    code.patchRel32(jMgBack, mgLoop);
    code.patchRel32(jMgFound1, code.offset());
    code.patchRel32(jMgFound2, code.offset());
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x40); code.emit8(8);
    code.emit8(0xE9);
    size_t jMgDone = code.offset(); code.emit32(0);
    code.patchRel32(jMgMiss, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jMgDone, code.offset());
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // timeNowNs() -> rax = monotonic nanoseconds (SYS_clock_gettime(CLOCK_MONOTONIC=1, &ts))
    stubs.timeNowNs = code.offset();
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(24); // sub rsp, 24
    code.emit8(0xBF); code.emit32(1);                                     // edi = CLOCK_MONOTONIC
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);                 // rsi = rsp (&ts)
    code.emit8(0xB8); code.emit32(228);                                   // eax = SYS_clock_gettime
    code.emit8(0x0F); code.emit8(0x05);                                   // syscall
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x04); code.emit8(0x24); // rax = ts.tv_sec
    code.emit8(0x48); code.emit8(0x69); code.emit8(0xC0); code.emit32(1000000000u); // imul rax, 1e9
    code.emit8(0x48); code.emit8(0x03); code.emit8(0x44); code.emit8(0x24); code.emit8(8); // add rax, ts.tv_nsec
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(24); // add rsp, 24
    code.emit8(0xC3);

    // timeSleepMs(rdi=ms) -> SYS_nanosleep(&ts, 0)
    stubs.timeSleepMs = code.offset();
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(24);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x8E);
    size_t jSlpSkip = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xF8); // rax = ms
    code.emit8(0x31); code.emit8(0xD2);                   // rdx = 0
    code.emit8(0xB9); code.emit32(1000);                  // rcx = 1000
    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF1); // div rcx -> rax=sec, rdx=remMs
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x04); code.emit8(0x24); // ts.tv_sec = sec
    code.emit8(0x48); code.emit8(0x69); code.emit8(0xD2); code.emit32(1000000u); // rdx *= 1e6
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x54); code.emit8(0x24); code.emit8(8); // ts.tv_nsec
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE7); // rdi = &ts
    code.emit8(0x31); code.emit8(0xF6);                   // rsi = 0
    code.emit8(0xB8); code.emit32(35);                    // SYS_nanosleep
    code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jSlpSkip, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(24);
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xC3);

    // strCharCodeAt(rdi=StrObj*, rsi=idx) -> rax=byte (0..255) or -1
    stubs.strCharCodeAt = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x88);
    size_t jCcNeg = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x77); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83);
    size_t jCcOob = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x07);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x30);
    code.emit8(0xC3);
    code.patchRel32(jCcNeg, code.offset());
    code.patchRel32(jCcOob, code.offset());
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0xC0); code.emit32(0xFFFFFFFFu);
    code.emit8(0xC3);

    // strSubstr(rdi=StrObj*, rsi=start, rdx=end) -> rax=StrObj*
    stubs.strSubstr = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = s
    // clamp start in [0, s->len]
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x89);
    size_t jSsS0 = code.offset(); code.emit32(0);
    code.emit8(0x31); code.emit8(0xF6);
    code.patchRel32(jSsS0, code.offset());
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(8); // len
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC6);
    code.emit8(0x0F); code.emit8(0x8E);
    size_t jSsS1 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.patchRel32(jSsS1, code.offset());
    // clamp end in [start, s->len]
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC2);
    code.emit8(0x0F); code.emit8(0x8E);
    size_t jSsE1 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2);
    code.patchRel32(jSsE1, code.offset());
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xF2);
    code.emit8(0x0F); code.emit8(0x8D);
    size_t jSsE2 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xF2);
    code.patchRel32(jSsE2, code.offset());
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = start
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xD6); // r14 = end - start
    code.emit8(0x4D); code.emit8(0x29); code.emit8(0xEE);
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x7E); code.emit8(16); // rdi = 16 + subLen
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x48); code.emit8(16); // rcx = rax + 16
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x08);                 // [rax] = rcx
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x70); code.emit8(8);  // [rax+8] = subLen
    code.emit8(0x50);                                                     // push StrObj*
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xCF);                 // rdi = dst
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24); // rsi = s->ptr
    code.emit8(0x4C); code.emit8(0x01); code.emit8(0xEE);                 // rsi += start
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF1);                 // rcx = subLen
    code.emit8(0xF3); code.emit8(0xA4);                                   // rep movsb
    code.emit8(0x58);                                                     // pop rax
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // strIndexOf(rdi=hay, rsi=needle) -> rax=idx or -1
    stubs.strIndexOf = code.offset();
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x47); code.emit8(8); // r8 = hay.len
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x4E); code.emit8(8); // r9 = ndl.len
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x84);
    size_t jIxZero = code.offset(); code.emit32(0);
    code.emit8(0x4D); code.emit8(0x39); code.emit8(0xC8); // if hay.len < ndl.len return -1
    code.emit8(0x0F); code.emit8(0x82);
    size_t jIxMiss1 = code.offset(); code.emit32(0);
    code.emit8(0x4D); code.emit8(0x29); code.emit8(0xC8); // r8 = maxStart = hay.len - ndl.len
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x17); // r10 = hay.ptr
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x1E); // r11 = ndl.ptr
    code.emit8(0x31); code.emit8(0xC0);                   // rax = i = 0
    size_t ixOuter = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xC0); // cmp i, maxStart
    code.emit8(0x0F); code.emit8(0x87);
    size_t jIxMiss2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x3C); code.emit8(0x02); // rdi = r10 + rax (REX.W|REX.B, NOT REX.X)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xDE);                   // rsi = r11
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xC9);                   // rcx = r9
    code.emit8(0xF3); code.emit8(0xA6);                                     // repe cmpsb
    code.emit8(0x0F); code.emit8(0x84);
    size_t jIxHit = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    code.emit8(0xE9);
    size_t jIxBack = code.offset(); code.emit32(0);
    code.patchRel32(jIxBack, ixOuter);
    code.patchRel32(jIxZero, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xC3);
    code.patchRel32(jIxMiss1, code.offset());
    code.patchRel32(jIxMiss2, code.offset());
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0xC0); code.emit32(0xFFFFFFFFu);
    code.patchRel32(jIxHit, code.offset());
    code.emit8(0xC3);

    // strToCase(rdi=StrObj*, rsi=0(lower)|1(upper)) -> rax=StrObj*
    stubs.strToCase = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = s
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = mode
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x7C); code.emit8(0x24); code.emit8(8);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC7); code.emit8(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x78); code.emit8(16); // rdi = dst
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x38);                 // [rax] = dst
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(8); // len
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x48); code.emit8(8);  // [rax+8] = len
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24); // rsi = src
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x84);
    size_t jTcDone = code.offset(); code.emit32(0);
    size_t tcLoop = code.offset();
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x16); // movzx edx, byte [rsi]
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xED); // mode == 1 (upper)?
    code.emit8(0x0F); code.emit8(0x84);
    size_t jTcLow = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('a');
    code.emit8(0x0F); code.emit8(0x82); size_t jTcS1 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('z');
    code.emit8(0x0F); code.emit8(0x87); size_t jTcS2 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0xEA); code.emit8(32);
    code.emit8(0xE9); size_t jTcSto1 = code.offset(); code.emit32(0);
    code.patchRel32(jTcLow, code.offset());
    code.emit8(0x80); code.emit8(0xFA); code.emit8('A');
    code.emit8(0x0F); code.emit8(0x82); size_t jTcS3 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('Z');
    code.emit8(0x0F); code.emit8(0x87); size_t jTcS4 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0xC2); code.emit8(32);
    code.patchRel32(jTcS1, code.offset());
    code.patchRel32(jTcS2, code.offset());
    code.patchRel32(jTcS3, code.offset());
    code.patchRel32(jTcS4, code.offset());
    code.patchRel32(jTcSto1, code.offset());
    code.emit8(0x88); code.emit8(0x17); // [rdi] = dl
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC7);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x85);
    size_t jTcBack = code.offset(); code.emit32(0);
    code.patchRel32(jTcBack, tcLoop);
    code.patchRel32(jTcDone, code.offset());
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // strStartsWith(rdi=s, rsi=pre) -> rax=0/1
    stubs.strStartsWith = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x4E); code.emit8(8); // rcx = pre.len
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x4F); code.emit8(8); // cmp pre.len, s.len
    code.emit8(0x0F); code.emit8(0x87); size_t jSwNo = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x84); size_t jSwYes = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3F);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x36);
    code.emit8(0xF3); code.emit8(0xA6);
    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
    code.emit8(0xC3);
    code.patchRel32(jSwYes, code.offset());
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xC3);
    code.patchRel32(jSwNo, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xC3);

    // strEndsWith(rdi=s, rsi=suf) -> rax=0/1
    stubs.strEndsWith = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x4E); code.emit8(8); // rcx = suf.len
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x47); code.emit8(8); // rax = s.len
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC1);                // cmp suf.len, s.len
    code.emit8(0x0F); code.emit8(0x87); size_t jEwNo = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x84); size_t jEwYes = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x29); code.emit8(0xC8);                // rax = s.len - suf.len
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3F);
    code.emit8(0x48); code.emit8(0x01); code.emit8(0xC7);                // rdi = s.ptr + offset
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x36);                // rsi = suf.ptr
    code.emit8(0xF3); code.emit8(0xA6);
    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
    code.emit8(0xC3);
    code.patchRel32(jEwYes, code.offset());
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xC3);
    code.patchRel32(jEwNo, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xC3);

    // strTrim(rdi=StrObj*) -> rax=StrObj* (trim ASCII space/tab/cr/lf)
    stubs.strTrim = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x4F); code.emit8(8); // rcx = len
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x07);                // rax = ptr
    code.emit8(0x31); code.emit8(0xF6);                                  // rsi = start = 0
    size_t trL = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xCE);
    code.emit8(0x0F); code.emit8(0x83); size_t jTrLDone = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x30); code.emit8(32); // <= ' '?
    code.emit8(0x0F); code.emit8(0x87); size_t jTrLDone2 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6);
    code.emit8(0xE9); size_t jTrLBack = code.offset(); code.emit32(0);
    code.patchRel32(jTrLBack, trL);
    code.patchRel32(jTrLDone, code.offset());
    code.patchRel32(jTrLDone2, code.offset());
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xCA); // rdx = end = len
    size_t trR = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xF2);
    code.emit8(0x0F); code.emit8(0x86); size_t jTrRDone = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0x7C); code.emit8(0x10); code.emit8(0xFF); code.emit8(32); // [rax+rdx-1] <= 32
    code.emit8(0x0F); code.emit8(0x87); size_t jTrRDone2 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xCA);
    code.emit8(0xE9); size_t jTrRBack = code.offset(); code.emit32(0);
    code.patchRel32(jTrRBack, trR);
    code.patchRel32(jTrRDone, code.offset());
    code.patchRel32(jTrRDone2, code.offset());
    code.emit8(0xE9); size_t jTrTail = code.offset(); code.emit32(0);
    code.patchRel32(jTrTail, stubs.strSubstr);

    // mapHas(rdi=MapObj*, rsi=key, rdx=isStrKey) -> rax=0/1
    stubs.mapHas = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x53);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xD6);
    code.emit8(0x31); code.emit8(0xDB);
    size_t mhLoop = code.offset();
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x1C); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0x83); size_t jMhMiss = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x6B); code.emit8(0xC3); code.emit8(24);
    code.emit8(0x49); code.emit8(0x03); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x48); code.emit8(16); // rcx = entry->isStrKey (mask bit 0)
    code.emit8(0x4C); code.emit8(0x31); code.emit8(0xF1);                 // xor rcx, r14
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xE1); code.emit8(1);  // rcx &= 1
    code.emit8(0x0F); code.emit8(0x85); size_t jMhN1 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xF7); code.emit8(0xC6); code.emit32(1); // test r14, 1
    code.emit8(0x0F); code.emit8(0x85); size_t jMhS = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x3B); code.emit8(0x28);
    code.emit8(0x0F); code.emit8(0x84); size_t jMhH1 = code.offset(); code.emit32(0);
    code.emit8(0xE9); size_t jMhN2 = code.offset(); code.emit32(0);
    code.patchRel32(jMhS, code.offset());
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x38);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE);
    code.emitRel32Call(stubs.strEq);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x85); size_t jMhH2 = code.offset(); code.emit32(0);
    code.patchRel32(jMhN1, code.offset());
    code.patchRel32(jMhN2, code.offset());
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9); size_t jMhB = code.offset(); code.emit32(0);
    code.patchRel32(jMhB, mhLoop);
    code.patchRel32(jMhH1, code.offset());
    code.patchRel32(jMhH2, code.offset());
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xE9); size_t jMhDone = code.offset(); code.emit32(0);
    code.patchRel32(jMhMiss, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jMhDone, code.offset());
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // mapKeys(rdi=MapObj*) -> rax=ArrObj*
    stubs.mapKeys = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = map
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0x24); // rdi = map->len
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = arr
    code.emit8(0x31); code.emit8(0xC9);                   // rcx = i = 0
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24); // rsi = map->len
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(16); // rdx = entries
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x7D); code.emit8(16); // rdi = arr->dataPtr
    // r9 = arr->dataPtr + cap*8; tag arr->cap top byte with 0xFE (per-element kind)
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x45); code.emit8(8);  // r8 = cap
    code.emit8(0x49); code.emit8(0xC1); code.emit8(0xE0); code.emit8(3);  // r8 = cap * 8
    code.emit8(0x4E); code.emit8(0x8D); code.emit8(0x0C); code.emit8(0x07); // r9 = rdi + r8
    code.emit8(0x49); code.emit8(0xBA); code.emit64(0xFEULL << 56);
    code.emit8(0x4D); code.emit8(0x09); code.emit8(0x55); code.emit8(8);  // or [r13+8], r10
    size_t mkLoop = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xF1);
    code.emit8(0x0F); code.emit8(0x83); size_t jMkDone = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x6B); code.emit8(0xC1); code.emit8(24);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x02); code.emit8(16); // r10 = isStrKey|valKind (before rax clobber)
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x04); code.emit8(0x02); // [rdx + i*24]
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x04); code.emit8(0xCF); // arr->dataPtr[i]
    code.emit8(0x41); code.emit8(0x83); code.emit8(0xE2); code.emit8(1);                   // r10d &= 1
    code.emit8(0x47); code.emit8(0x8D); code.emit8(0x14); code.emit8(0x52);                // r10d = r10d * 3 (0=INT, 3=STRING)
    code.emit8(0x45); code.emit8(0x88); code.emit8(0x14); code.emit8(0x09);                // kinds[i] = r10b
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jMkBack = code.offset(); code.emit32(0);
    code.patchRel32(jMkBack, mkLoop);
    code.patchRel32(jMkDone, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // arrRemove(rdi=ArrObj*, rsi=idx) -> rax=removed val
    stubs.arrRemove = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F); // rcx = len
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x88); size_t jRmBad1 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xCE);
    code.emit8(0x0F); code.emit8(0x83); size_t jRmBad2 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(16); // rdx = dataPtr
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x04); code.emit8(0xF2); // rax = dataPtr[idx]
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC9);                   // rcx = len - 1
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x0F);                   // arr->len = len - 1
    size_t rmLoop = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xCE);
    code.emit8(0x0F); code.emit8(0x83); size_t jRmDone = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x44); code.emit8(0xF2); code.emit8(8); // r8 = data[i+1]
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x04); code.emit8(0xF2);                // data[i] = r8
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6);
    code.emit8(0xE9); size_t jRmBack = code.offset(); code.emit32(0);
    code.patchRel32(jRmBack, rmLoop);
    code.patchRel32(jRmDone, code.offset());
    code.emit8(0xB8); code.emit32(1); // return true (matches JIT)
    code.emit8(0xC3);
    code.patchRel32(jRmBad1, code.offset());
    code.patchRel32(jRmBad2, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xC3);

    // mapValues(rdi=MapObj*) -> rax=ArrObj*
    stubs.mapValues = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = map
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0x24); // rdi = map->len
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = arr
    code.emit8(0x31); code.emit8(0xC9);                   // rcx = i = 0
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24); // rsi = map->len
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(16); // rdx = entries
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x7D); code.emit8(16); // rdi = arr->dataPtr
    // r9 = arr->dataPtr + cap*8; tag arr->cap top byte with 0xFE (per-element kind)
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x45); code.emit8(8);  // r8 = cap
    code.emit8(0x49); code.emit8(0xC1); code.emit8(0xE0); code.emit8(3);  // r8 = cap * 8
    code.emit8(0x4E); code.emit8(0x8D); code.emit8(0x0C); code.emit8(0x07); // r9 = rdi + r8
    code.emit8(0x49); code.emit8(0xBA); code.emit64(0xFEULL << 56);
    code.emit8(0x4D); code.emit8(0x09); code.emit8(0x55); code.emit8(8);  // or [r13+8], r10
    size_t mvLoop = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xF1);
    code.emit8(0x0F); code.emit8(0x83); size_t jMvDone = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x6B); code.emit8(0xC1); code.emit8(24);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x02); code.emit8(16); // r10 = isStrKey|valKind (before rax clobber)
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x02); code.emit8(8); // [rdx + i*24 + 8]
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x04); code.emit8(0xCF);                // arr->dataPtr[i]
    code.emit8(0x49); code.emit8(0xC1); code.emit8(0xEA); code.emit8(8);                   // r10 >>= 8
    code.emit8(0x41); code.emit8(0x81); code.emit8(0xE2); code.emit32(0xFF);               // r10d &= 0xFF
    code.emit8(0x45); code.emit8(0x85); code.emit8(0xD2);                                  // test r10d, r10d
    code.emit8(0x74); code.emit8(0x03);                                                    // jz +3
    code.emit8(0x41); code.emit8(0xFF); code.emit8(0xCA);                                  // dec r10d
    code.emit8(0x45); code.emit8(0x88); code.emit8(0x14); code.emit8(0x09);                // kinds[i] = r10b
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jMvBack = code.offset(); code.emit32(0);
    code.patchRel32(jMvBack, mvLoop);
    code.patchRel32(jMvDone, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // intToStr(rdi=int64) -> rax=StrObj*
    stubs.intToStr = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(48);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x45); code.emit8(0xFF); // r8 = &rbp[-1]
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0xC1);                   // r9 = r8
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xD2);                   // r10d = neg
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xF8);                   // rax = rdi
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x89); size_t jIsPos = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0xBA); code.emit32(1);
    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xD8);
    code.patchRel32(jIsPos, code.offset());
    code.emit8(0xB9); code.emit32(10);
    size_t isLoop = code.offset();
    code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF1);
    code.emit8(0x80); code.emit8(0xC2); code.emit8('0');
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC9);
    code.emit8(0x41); code.emit8(0x88); code.emit8(0x11);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x85); size_t jIsB = code.offset(); code.emit32(0);
    code.patchRel32(jIsB, isLoop);
    code.emit8(0x45); code.emit8(0x85); code.emit8(0xD2);
    code.emit8(0x0F); code.emit8(0x84); size_t jIsE = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC9);
    code.emit8(0x41); code.emit8(0xC6); code.emit8(0x01); code.emit8('-');
    code.patchRel32(jIsE, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xC2); // rdx = r8 - r9 (len)
    code.emit8(0x4C); code.emit8(0x29); code.emit8(0xCA);
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0xCC); // r12 = src (r9)
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xD5); // r13 = len
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x7A); code.emit8(16); // alloc 16 + len
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x78); code.emit8(16); // rdi = dst
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x38);                 // [rax] = dst
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x68); code.emit8(8);  // [rax+8] = len
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE6);                 // rsi = src
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE9);                 // rcx = len
    code.emit8(0xF3); code.emit8(0xA4);                                   // rep movsb
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(48);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // strReplace(rdi=s, rsi=old, rdx=new) -> rax=StrObj* (replaces all occurrences)
    stubs.strReplace = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = s
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = old
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xD6); // r14 = new
    // If old.len == 0 return s
    code.emit8(0x49); code.emit8(0x83); code.emit8(0x7D); code.emit8(8); code.emit8(0);
    code.emit8(0x0F); code.emit8(0x84); size_t jSrRetS = code.offset(); code.emit32(0);
    // acc = empty StrObj "" (len=0)
    code.emit8(0xBF); code.emit32(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x00); // [rax] = rax (non-null)
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x40); code.emit8(8); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7); // r15 = acc
    code.emit8(0x31); code.emit8(0xDB);                   // rbx = pos = 0
    size_t srLoop = code.offset();
    // tail = strSubstr(r12, rbx, r12->len)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDE);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(8);
    code.emitRel32Call(stubs.strSubstr);
    code.emit8(0x50); // push tail
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE);
    code.emitRel32Call(stubs.strIndexOf);
    code.emit8(0x59); // pop tail
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jSrRest = code.offset(); code.emit32(0);
    // Found at offset rax inside tail: prefix = strSubstr(tail, 0, rax)
    code.emit8(0x50); // push matchIdx
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xCF); // rdi = tail
    code.emit8(0x31); code.emit8(0xF6);                   // rsi = 0
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = matchIdx
    code.emitRel32Call(stubs.strSubstr);
    // acc = strConcat(acc, prefix)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.strConcat);
    // acc = strConcat(acc, new)
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7); // r15 = new acc
    code.emit8(0x58); // pop matchIdx
    code.emit8(0x48); code.emit8(0x01); code.emit8(0xC3); // pos += matchIdx
    code.emit8(0x49); code.emit8(0x03); code.emit8(0x5D); code.emit8(8); // pos += old.len
    code.emit8(0xE9); size_t jSrBack = code.offset(); code.emit32(0);
    code.patchRel32(jSrBack, srLoop);
    // Append remaining tail
    code.patchRel32(jSrRest, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xCE);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0xE9); size_t jSrDone = code.offset(); code.emit32(0);
    code.patchRel32(jSrRetS, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);
    code.patchRel32(jSrDone, code.offset());
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // strReplaceFirst(rdi=s, rsi=old, rdx=new) -> rax=StrObj* (first occurrence only)
    stubs.strReplaceFirst = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x53);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = s
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = old
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xD6); // r14 = new
    // If old.len == 0 return s
    code.emit8(0x49); code.emit8(0x83); code.emit8(0x7D); code.emit8(8); code.emit8(0);
    code.emit8(0x0F); code.emit8(0x84); size_t jSrfRetS = code.offset(); code.emit32(0);
    // idx = strIndexOf(s, old)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE);
    code.emitRel32Call(stubs.strIndexOf);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jSrfMiss = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC3); // rbx = idx
    // prefix = strSubstr(s, 0, idx)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x31); code.emit8(0xF6);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDA);
    code.emitRel32Call(stubs.strSubstr);
    // tmp = strConcat(prefix, new)
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x50); // push tmp
    // tail = strSubstr(s, idx + old.len, s.len)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDE);
    code.emit8(0x49); code.emit8(0x03); code.emit8(0x75); code.emit8(8);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(8);
    code.emitRel32Call(stubs.strSubstr);
    code.emit8(0x5F); // pop tmp -> rdi
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = tail
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0xE9); size_t jSrfDone = code.offset(); code.emit32(0);
    code.patchRel32(jSrfRetS, code.offset());
    code.patchRel32(jSrfMiss, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);
    code.patchRel32(jSrfDone, code.offset());
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // strReplaceLast(rdi=s, rsi=old, rdx=new) -> rax=StrObj* (last occurrence only)
    stubs.strReplaceLast = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = s
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = old
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xD6); // r14 = new
    // If old.len == 0 return s
    code.emit8(0x49); code.emit8(0x83); code.emit8(0x7D); code.emit8(8); code.emit8(0);
    code.emit8(0x0F); code.emit8(0x84); size_t jSrlRetS = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0xC7); code.emit32(0xFFFFFFFFu); // r15 = lastIdx = -1
    code.emit8(0x31); code.emit8(0xDB); // rbx = pos = 0
    size_t srlLoop = code.offset();
    // tail = strSubstr(r12, rbx, r12->len)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDE);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(8);
    code.emitRel32Call(stubs.strSubstr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE);
    code.emitRel32Call(stubs.strIndexOf);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jSrlFoundDone = code.offset(); code.emit32(0);
    // lastIdx = pos + rax; pos = lastIdx + 1 (handles overlapping occurrences like "aaaa" / "aa")
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x3C); code.emit8(0x03); // lea r15, [rbx + rax]
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x5F); code.emit8(1);    // lea rbx, [r15 + 1]
    code.emit8(0xE9); size_t jSrlBack = code.offset(); code.emit32(0);
    code.patchRel32(jSrlBack, srlLoop);
    code.patchRel32(jSrlFoundDone, code.offset());
    // If lastIdx < 0 return s
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x88); size_t jSrlMiss = code.offset(); code.emit32(0);
    // prefix = strSubstr(s, 0, lastIdx)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x31); code.emit8(0xF6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFA);
    code.emitRel32Call(stubs.strSubstr);
    // tmp = strConcat(prefix, new)
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x50); // push tmp
    // tail = strSubstr(s, lastIdx + old.len, s.len)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFE);
    code.emit8(0x49); code.emit8(0x03); code.emit8(0x75); code.emit8(8);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(8);
    code.emitRel32Call(stubs.strSubstr);
    code.emit8(0x5F); // pop tmp -> rdi
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = tail
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0xE9); size_t jSrlDone = code.offset(); code.emit32(0);
    code.patchRel32(jSrlRetS, code.offset());
    code.patchRel32(jSrlMiss, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);
    code.patchRel32(jSrlDone, code.offset());
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // strSplit(rdi=s, rsi=delim) -> rax=ArrObj* of StrObj*
    stubs.strSplit = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = s
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = delim
    code.emit8(0x31); code.emit8(0xFF);                   // rdi = 0
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6); // r14 = out arr
    code.emit8(0x48); code.emit8(0xB9); code.emit64((3ULL + 1ULL) << 56); // tag elemKind = STRING
    code.emit8(0x49); code.emit8(0x09); code.emit8(0x4E); code.emit8(8);  // or [r14+8], rcx
    code.emit8(0x31); code.emit8(0xDB);                   // rbx = pos = 0
    // If delim.len == 0 push s and return
    code.emit8(0x49); code.emit8(0x83); code.emit8(0x7D); code.emit8(8); code.emit8(0);
    code.emit8(0x0F); code.emit8(0x84); size_t jSpEmptyDelim = code.offset(); code.emit32(0);
    size_t spLoop = code.offset();
    // tail = strSubstr(r12, rbx, r12->len)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDE);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(8);
    code.emitRel32Call(stubs.strSubstr);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7); // r15 = tail
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE);
    code.emitRel32Call(stubs.strIndexOf);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jSpLast = code.offset(); code.emit32(0);
    // Found at offset rax in tail
    code.emit8(0x50); // push matchIdx
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emit8(0x31); code.emit8(0xF6);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2);
    code.emitRel32Call(stubs.strSubstr);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.arrPush);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x58); // pop matchIdx
    code.emit8(0x48); code.emit8(0x01); code.emit8(0xC3);
    code.emit8(0x49); code.emit8(0x03); code.emit8(0x5D); code.emit8(8);
    code.emit8(0xE9); size_t jSpBack = code.offset(); code.emit32(0);
    code.patchRel32(jSpBack, spLoop);
    // Push remaining tail
    code.patchRel32(jSpLast, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFE);
    code.emitRel32Call(stubs.arrPush);
    code.emit8(0xE9); size_t jSpDone = code.offset(); code.emit32(0);
    code.patchRel32(jSpEmptyDelim, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE6);
    code.emitRel32Call(stubs.arrPush);
    code.patchRel32(jSpDone, code.offset());
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // timeFormatUtc() -> rax=StrObj* "YYYY-MM-DD HH:MM:SS" (SYS_clock_gettime(CLOCK_REALTIME))
    stubs.timeFormatUtc = code.offset();
    code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(48);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x41); code.emit8(0x57);
    // clock_gettime(0, &ts at [rbp-16])
    code.emit8(0x31); code.emit8(0xFF);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x75); code.emit8(0xF0);
    code.emit8(0xB8); code.emit32(228);
    code.emit8(0x0F); code.emit8(0x05);
    // days = sec / 86400 (r12), rem = sec % 86400 (r13)
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x45); code.emit8(0xF0);
    code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0xB9); code.emit32(86400);
    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF1);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = days
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xD5); // r13 = rem
    // Find year (r14 = 1970)
    code.emit8(0x41); code.emit8(0xBE); code.emit32(1970);
    size_t yrLoop = code.offset();
    // leap = ((y % 4 == 0) && (y % 100 != 0)) || (y % 400 == 0)
    code.emit8(0xB9); code.emit32(365);
    code.emit8(0x41); code.emit8(0xF6); code.emit8(0xC6); code.emit8(3);
    code.emit8(0x0F); code.emit8(0x85); size_t jNotLeap = code.offset(); code.emit32(0);
    code.emit8(0xB9); code.emit32(366);
    code.patchRel32(jNotLeap, code.offset());
    code.emit8(0x49); code.emit8(0x39); code.emit8(0xCC); // cmp days, daysInYear
    code.emit8(0x0F); code.emit8(0x82); size_t jYrDone = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x29); code.emit8(0xCC);
    code.emit8(0x41); code.emit8(0xFF); code.emit8(0xC6);
    code.emit8(0xE9); size_t jYrBack = code.offset(); code.emit32(0);
    code.patchRel32(jYrBack, yrLoop);
    code.patchRel32(jYrDone, code.offset());
    // Month table at [rbp-32] (12 bytes: 31,28,31,30,31,30,31,31,30,31,30,31)
    static constexpr uint8_t mdays[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    for (int i = 0; i < 12; ++i) {
        code.emit8(0xC6); code.emit8(0x45); code.emit8(static_cast<uint8_t>(0xE0 + i)); code.emit8(mdays[i]);
    }
    // If year % 4 == 0 set Feb = 29
    code.emit8(0x41); code.emit8(0xF6); code.emit8(0xC6); code.emit8(3);
    code.emit8(0x0F); code.emit8(0x85); size_t jNoFeb29 = code.offset(); code.emit32(0);
    code.emit8(0xC6); code.emit8(0x45); code.emit8(0xE1); code.emit8(29);
    code.patchRel32(jNoFeb29, code.offset());
    // Find month (r15 = 0..11)
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xFF);
    size_t moLoop = code.offset();
    code.emit8(0x41); code.emit8(0x83); code.emit8(0xFF); code.emit8(11);
    code.emit8(0x0F); code.emit8(0x83); size_t jMoDone = code.offset(); code.emit32(0);
    code.emit8(0x42); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x4C); code.emit8(0x3D); code.emit8(0xE0); // movzx ecx, [rbp+r15-32]
    code.emit8(0x49); code.emit8(0x39); code.emit8(0xCC);
    code.emit8(0x0F); code.emit8(0x82); size_t jMoDone2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x29); code.emit8(0xCC);
    code.emit8(0x41); code.emit8(0xFF); code.emit8(0xC7);
    code.emit8(0xE9); size_t jMoBack = code.offset(); code.emit32(0);
    code.patchRel32(jMoBack, moLoop);
    code.patchRel32(jMoDone, code.offset());
    code.patchRel32(jMoDone2, code.offset());
    // r15 = month (1..12), r12 = day (1..31)
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC7);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC4);
    // Allocate StrObj (16 + 19 -> 48 bytes aligned)
    code.emit8(0xBF); code.emit32(48);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x78); code.emit8(16); // rdi = buf
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x38);
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x40); code.emit8(8); code.emit32(19);
    // Helper macro: write 2-digit number from ecx at [rdi+off]
    auto emit2Dig = [&](uint8_t off) {
        code.emit8(0x89); code.emit8(0xC8); // eax = ecx
        code.emit8(0x31); code.emit8(0xD2);
        code.emit8(0xBE); code.emit32(10);
        code.emit8(0xF7); code.emit8(0xF6); // eax = q, edx = r
        code.emit8(0x04); code.emit8('0');
        code.emit8(0x80); code.emit8(0xC2); code.emit8('0');
        code.emit8(0x88); code.emit8(0x47); code.emit8(off);
        code.emit8(0x88); code.emit8(0x57); code.emit8(static_cast<uint8_t>(off + 1));
    };
    code.emit8(0x50); // save StrObj*
    // Year (4 digits at 0..3)
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xF0); // eax = year
    code.emit8(0x31); code.emit8(0xD2); code.emit8(0xBE); code.emit32(100); code.emit8(0xF7); code.emit8(0xF6); // q=century, r=yr2
    code.emit8(0x89); code.emit8(0xC1); // ecx = century
    code.emit8(0x52); // save yr2
    emit2Dig(0);
    code.emit8(0x59); // ecx = yr2
    emit2Dig(2);
    code.emit8(0xC6); code.emit8(0x47); code.emit8(4); code.emit8('-');
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xF9); emit2Dig(5); // month
    code.emit8(0xC6); code.emit8(0x47); code.emit8(7); code.emit8('-');
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xE1); emit2Dig(8); // day
    code.emit8(0xC6); code.emit8(0x47); code.emit8(10); code.emit8(' ');
    // rem (r13) -> hh, mm, ss
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0x31); code.emit8(0xD2); code.emit8(0xBE); code.emit32(3600); code.emit8(0xF7); code.emit8(0xF6);
    code.emit8(0x89); code.emit8(0xC1); code.emit8(0x52); emit2Dig(11); // hh
    code.emit8(0xC6); code.emit8(0x47); code.emit8(13); code.emit8(':');
    code.emit8(0x58); // rem2
    code.emit8(0x31); code.emit8(0xD2); code.emit8(0xBE); code.emit32(60); code.emit8(0xF7); code.emit8(0xF6);
    code.emit8(0x89); code.emit8(0xC1); code.emit8(0x52); emit2Dig(14); // mm
    code.emit8(0xC6); code.emit8(0x47); code.emit8(16); code.emit8(':');
    code.emit8(0x59); emit2Dig(17); // ss
    code.emit8(0x58); // pop StrObj*
    code.emit8(0x41); code.emit8(0x5F);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(48);
    code.emit8(0x5D);
    code.emit8(0xC3);

    // Helper lambda to allocate a small constant StrObj in-line on heap
    auto emitHeapConstStr = [&](const char* lit, size_t n) {
        size_t sz = (16 + n + 15) & ~size_t(15);
        code.emit8(0xBF); code.emit32(static_cast<uint32_t>(sz));
        code.emitRel32Call(stubs.allocBytes);
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x48); code.emit8(16);
        code.emit8(0x48); code.emit8(0x89); code.emit8(0x08);
        code.emit8(0x48); code.emit8(0xC7); code.emit8(0x40); code.emit8(8); code.emit32(static_cast<uint32_t>(n));
        for (size_t i = 0; i < n; ++i) {
            size_t disp = 16 + i;
            if (disp <= 127) {
                code.emit8(0xC6); code.emit8(0x40); code.emit8(static_cast<uint8_t>(disp));
            } else {
                code.emit8(0xC6); code.emit8(0x80); code.emit32(static_cast<uint32_t>(disp));
            }
            code.emit8(static_cast<uint8_t>(lit[i]));
        }
    };

    // pathJoin(rdi=a, rsi=b) -> rax=StrObj* (a + "/" + b)
    stubs.pathJoin = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = a
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = b
    emitHeapConstStr("/", 1);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = "/"
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7); // rdi = a
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = a + "/"
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE); // rsi = b
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // pathDirname(rdi=p) -> rax=StrObj* (substring before last '/')
    stubs.pathDirname = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x4F); code.emit8(8); // rcx = len
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x07);                // rax = ptr
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xCA);                // rdx = i = len
    size_t pdL = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xD2);
    code.emit8(0x0F); code.emit8(0x84); size_t jPdDot = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xCA);
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x10); code.emit8('/');
    code.emit8(0x0F); code.emit8(0x85); size_t jPdB = code.offset(); code.emit32(0);
    code.patchRel32(jPdB, pdL);
    code.emit8(0x31); code.emit8(0xF6); // rsi = 0, rdx = slashIdx
    code.emit8(0xE9); size_t jPdTail = code.offset(); code.emit32(0);
    code.patchRel32(jPdTail, stubs.strSubstr);
    code.patchRel32(jPdDot, code.offset());
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    emitHeapConstStr(".", 1);
    code.emit8(0x5D); code.emit8(0xC3);

    // pathBasename(rdi=p) -> rax=StrObj* (substring after last '/')
    stubs.pathBasename = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(8); // rdx = len
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x07);                // rax = ptr
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xD6);                // rsi = i = len
    size_t pbL = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x84); size_t jPbGo = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xCE);
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x30); code.emit8('/');
    code.emit8(0x0F); code.emit8(0x85); size_t jPbB = code.offset(); code.emit32(0);
    code.patchRel32(jPbB, pbL);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6); // start = slashIdx + 1
    code.patchRel32(jPbGo, code.offset());
    code.emit8(0xE9); size_t jPbTail = code.offset(); code.emit32(0);
    code.patchRel32(jPbTail, stubs.strSubstr);

    // pathExt(rdi=p) -> rax=StrObj* (extension including '.' after last '/', or "")
    stubs.pathExt = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(8); // rdx = len
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x07);                // rax = ptr
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xD6);                // rsi = i = len
    size_t peL = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x84); size_t jPeNone = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xCE);
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x30); code.emit8('/');
    code.emit8(0x0F); code.emit8(0x84); size_t jPeNone2 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x30); code.emit8('.');
    code.emit8(0x0F); code.emit8(0x85); size_t jPeB = code.offset(); code.emit32(0);
    code.patchRel32(jPeB, peL);
    code.emit8(0xE9); size_t jPeTail = code.offset(); code.emit32(0);
    code.patchRel32(jPeTail, stubs.strSubstr);
    code.patchRel32(jPeNone, code.offset());
    code.patchRel32(jPeNone2, code.offset());
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    emitHeapConstStr("", 0);
    code.emit8(0x5D); code.emit8(0xC3);

    // strTemplate(rdi=tmpl, rsi=MapObj*) -> rax=StrObj* (replaces "{{key}}" with str val)
    stubs.strTemplate = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = result str
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = map
    emitHeapConstStr("{{", 2);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6); // r14 = "{{"
    emitHeapConstStr("}}", 2);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7); // r15 = "}}"
    code.emit8(0x31); code.emit8(0xDB);                   // rbx = i = 0
    size_t stL = code.offset();
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x5D); code.emit8(0); // cmp i, map->len
    code.emit8(0x0F); code.emit8(0x83); size_t jStDone = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x6B); code.emit8(0xC3); code.emit8(24);
    code.emit8(0x49); code.emit8(0x03); code.emit8(0x45); code.emit8(16); // rax = &entries[i]
    code.emit8(0x50); // save entryPtr
    // placeholder = "{{" + entry.key + "}}"
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x30); // rsi = key
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFE);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x59); // rcx = entryPtr
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x51); code.emit8(8); // rdx = val (assumed StrObj*)
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = placeholder
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7); // rdi = result
    code.emitRel32Call(stubs.strReplace);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = result
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9); size_t jStB = code.offset(); code.emit32(0);
    code.patchRel32(jStB, stL);
    code.patchRel32(jStDone, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // strFormat(rdi=fmt, rsi=ArrObj*) -> rax=StrObj* (replaces "{}" sequentially)
    stubs.strFormat = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = result str
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = arr
    emitHeapConstStr("{}", 2);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6); // r14 = "{}"
    code.emit8(0x31); code.emit8(0xDB);                   // rbx = i = 0
    size_t sfL = code.offset();
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x5D); code.emit8(0); // cmp i, arr->len
    code.emit8(0x0F); code.emit8(0x83); size_t jSfDone = code.offset(); code.emit32(0);
    // idx = strIndexOf(result, "{}")
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF6);
    code.emitRel32Call(stubs.strIndexOf);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jSfDone2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7); // r15 = idx
    // prefix = strSubstr(result, 0, idx)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x31); code.emit8(0xF6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFA);
    code.emitRel32Call(stubs.strSubstr);
    code.emit8(0x50); // push prefix
    // val = arr->data[i] (assume StrObj*)
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4D); code.emit8(16);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x34); code.emit8(0xD9); // rsi = val
    code.emit8(0x5F); // rdi = prefix
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x50); // push prefix+val
    // tail = strSubstr(result, idx+2, result->len)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x77); code.emit8(2);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(8);
    code.emitRel32Call(stubs.strSubstr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = tail
    code.emit8(0x5F);                                     // rdi = prefix+val
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = new result
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9); size_t jSfB = code.offset(); code.emit32(0);
    code.patchRel32(jSfB, sfL);
    code.patchRel32(jSfDone, code.offset());
    code.patchRel32(jSfDone2, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // toCStr(rdi=StrObj*) -> rax=nul-terminated char*
    stubs.toCStr = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = s
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7F); code.emit8(8);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC7); // len + 1
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // dst
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24); // src
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(8); // len
    code.emit8(0xF3); code.emit8(0xA4);
    code.emit8(0xC6); code.emit8(0x07); code.emit8(0); // nul byte
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // fileWrite(rdi=path, rsi=body) -> rax=1/0
    stubs.fileWrite = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF4); // r12 = body
    code.emitRel32Call(stubs.toCStr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = cpath
    code.emit8(0xBE); code.emit32(0x241);                 // O_WRONLY | O_CREAT | O_TRUNC
    code.emit8(0xBA); code.emit32(0644);                  // mode 0644
    code.emit8(0xB8); code.emit32(2);                     // SYS_open
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jFwFail = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = fd
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24); // rsi = body->ptr
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(8); // rdx = body->len
    code.emit8(0xB8); code.emit32(1);                     // SYS_write
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xB8); code.emit32(3);                     // SYS_close
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xE9); size_t jFwDone = code.offset(); code.emit32(0);
    code.patchRel32(jFwFail, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jFwDone, code.offset());
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // fileRead(rdi=path) -> rax=StrObj* (reads up to 64 KB)
    stubs.fileRead = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emitRel32Call(stubs.toCStr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x31); code.emit8(0xF6); // O_RDONLY
    code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0xB8); code.emit32(2);   // SYS_open
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jFrFail = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = fd
    code.emit8(0xBF); code.emit32(65536 + 16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = StrObj*
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x70); code.emit8(16); // rsi = buf
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x75); code.emit8(0);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7); // rdi = fd
    code.emit8(0xBA); code.emit32(65536);
    code.emit8(0x31); code.emit8(0xC0); // SYS_read
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x89); size_t jFrOk = code.offset(); code.emit32(0);
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jFrOk, code.offset());
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x45); code.emit8(8); // str->len = got
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0xB8); code.emit32(3); // SYS_close
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0xE9); size_t jFrDone = code.offset(); code.emit32(0);
    code.patchRel32(jFrFail, code.offset());
    emitHeapConstStr("", 0);
    code.patchRel32(jFrDone, code.offset());
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // fileUnlink(rdi=path) -> rax=1/0
    stubs.fileUnlink = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emitRel32Call(stubs.toCStr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0xB8); code.emit32(87); // SYS_unlink
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
    code.emit8(0x5D); code.emit8(0xC3);

    // fileExists(rdi=path(StrObj*)) -> rax=1/0 via SYS_access(path, F_OK=0)
    stubs.fileExists = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emitRel32Call(stubs.toCStr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x31); code.emit8(0xF6); // xor esi, esi (F_OK = 0)
    code.emit8(0xB8); code.emit32(21); // SYS_access
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
    code.emit8(0x5D); code.emit8(0xC3);

    // sysArgs() -> rax=ArrObj* of StrObj* from argv[1..argc-1]
    stubs.sysArgs = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x53);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x31); code.emit8(0xFF); // rdi = 0
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = arr
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2038ULL);
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x2B); // r13 = argc
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2040ULL);
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x33); // r14 = argv
    code.emit8(0x41); code.emit8(0xBF); code.emit32(1);   // r15d = 1
    size_t lSysArgLoop = code.offset();
    code.emit8(0x4D); code.emit8(0x39); code.emit8(0xEF); // cmp r15, r13
    code.emit8(0x0F); code.emit8(0x8D); size_t jSysArgDone = code.offset(); code.emit32(0);
    code.emit8(0x4B); code.emit8(0x8B); code.emit8(0x1C); code.emit8(0xFE); // rbx = [r14 + r15*8]
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xDB); // test rbx, rbx
    code.emit8(0x0F); code.emit8(0x84); size_t jSysArgSkip = code.offset(); code.emit32(0);
    // rcx = strlen(rbx)
    code.emit8(0x31); code.emit8(0xC9);
    size_t lSysArgLen = code.offset();
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x0B); code.emit8(0x00); // cmp byte [rbx+rcx], 0
    code.emit8(0x74); code.emit8(5);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1); // inc rcx
    code.emit8(0xEB); code.emit8(static_cast<uint8_t>(static_cast<int8_t>(lSysArgLen - (code.offset() + 1))));
    code.emit8(0x51); // save len
    code.emit8(0xBF); code.emit32(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x59); // restore len
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x18);       // [rax] = ptr
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x48); code.emit8(8); // [rax+8] = len
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);       // rdi = arr
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);       // rsi = strObj
    code.emitRel32Call(stubs.arrPush);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4);       // r12 = arr
    size_t skipTarget = code.offset();
    code.patchRel32(jSysArgSkip, skipTarget);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC7); // inc r15
    code.emit8(0xE9); code.emit32(static_cast<uint32_t>(static_cast<int32_t>(lSysArgLoop - (code.offset() + 4))));
    size_t doneTarget = code.offset();
    code.patchRel32(jSysArgDone, doneTarget);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0); // rax = r12
    code.emit8(0x41); code.emit8(0x5F);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5B);
    code.emit8(0x5D); code.emit8(0xC3);

    // sysIsDir(rdi=path(StrObj*)) -> rax=1/0 via SYS_stat(path, &st)
    stubs.sysIsDir = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(144);
    code.emitRel32Call(stubs.toCStr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = path
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6); // rsi = rsp (struct stat)
    code.emit8(0xB8); code.emit32(4);                     // SYS_stat
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
    code.emit8(0x0F); code.emit8(0x85); size_t jIsDirFalse = code.offset(); code.emit32(0);
    code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(24); // eax = st_mode
    code.emit8(0x25); code.emit32(0xF000);                // and eax, S_IFMT
    code.emit8(0x3D); code.emit32(0x4000);                // cmp eax, S_IFDIR
    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0); // sete al
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0); // movzx eax, al
    code.emit8(0xE9); size_t jIsDirDone = code.offset(); code.emit32(0);
    code.patchRel32(jIsDirFalse, code.offset());
    code.emit8(0x31); code.emit8(0xC0);                   // xor eax, eax
    code.patchRel32(jIsDirDone, code.offset());
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(144);
    code.emit8(0x5D); code.emit8(0xC3);

    // strCmp(rdi=StrObj* a, rsi=StrObj* b) -> rax=-1/0/1 (lexicographic unsigned bytes)
    size_t strCmpStub = code.offset();
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x07);             // mov r8, [rdi] (a.ptr)
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x0E);             // mov r9, [rsi] (b.ptr)
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x4F); code.emit8(8); // mov rcx, [rdi+8] (a.len)
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x56); code.emit8(8); // mov r10, [rsi+8] (b.len)
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xCA);             // mov rdx, rcx (minLen)
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xD2);             // cmp rdx, r10
    code.emit8(0x0F); code.emit8(0x8E); size_t jScMinOk = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xD2);             // mov rdx, r10
    code.patchRel32(jScMinOk, code.offset());
    code.emit8(0x31); code.emit8(0xC0);                               // xor eax, eax (i=0)
    size_t scLoop = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xD0);             // cmp rax, rdx
    code.emit8(0x0F); code.emit8(0x83); size_t jScPrefix = code.offset(); code.emit32(0);
    code.emit8(0x45); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x1C); code.emit8(0x00); // movzx r11d, byte [r8+rax]
    code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x3C); code.emit8(0x01); // movzx edi, byte [r9+rax]
    code.emit8(0x41); code.emit8(0x39); code.emit8(0xFB);             // cmp r11d, edi
    code.emit8(0x0F); code.emit8(0x85); size_t jScDiff = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);             // inc rax
    code.emit8(0xE9); code.emit32(static_cast<uint32_t>(static_cast<int32_t>(scLoop - (code.offset() + 4))));
    code.patchRel32(jScPrefix, code.offset());
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xD1);             // cmp rcx, r10
    code.emit8(0x0F); code.emit8(0x82); size_t jScLess1 = code.offset(); code.emit32(0);
    code.emit8(0x0F); code.emit8(0x87); size_t jScGreater1 = code.offset(); code.emit32(0);
    code.emit8(0x31); code.emit8(0xC0);                               // xor eax, eax
    code.emit8(0xC3);                                                 // ret
    size_t scGreater = code.offset();
    code.emit8(0xB8); code.emit32(1);                                 // mov eax, 1
    code.emit8(0xC3);                                                 // ret
    size_t scLess = code.offset();
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0xC0); code.emit32(0xFFFFFFFFu); // mov rax, -1
    code.emit8(0xC3);                                                 // ret
    code.patchRel32(jScDiff, code.offset());
    code.emit8(0x0F); code.emit8(0x82); size_t jScLess2 = code.offset(); code.emit32(0);
    code.emit8(0xE9); size_t jScGreater2 = code.offset(); code.emit32(0);
    code.patchRel32(jScLess1, scLess);
    code.patchRel32(jScLess2, scLess);
    code.patchRel32(jScGreater1, scGreater);
    code.patchRel32(jScGreater2, scGreater);

    // sysListDir(rdi=path(StrObj*)) -> rax=ArrObj* of sorted StrObj* via SYS_open(O_RDONLY|O_CLOEXEC) + SYS_getdents64
    stubs.sysListDir = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x53);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(4096);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xFB); // rbx = path StrObj*
    code.emit8(0x31); code.emit8(0xFF);                   // rdi = 0
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = out arr
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDF); // rdi = path StrObj*
    code.emitRel32Call(stubs.toCStr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = cstr
    code.emit8(0xBE); code.emit32(0x80000);               // esi = O_RDONLY | O_CLOEXEC
    code.emit8(0x31); code.emit8(0xD2);                   // edx = 0
    code.emit8(0xB8); code.emit32(2);                     // SYS_open
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
    code.emit8(0x0F); code.emit8(0x88); size_t jLdNoOpen = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = fd
    size_t lLdRead = code.offset();
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF); // rdi = fd
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6); // rsi = rsp (buf)
    code.emit8(0xBA); code.emit32(4096);                  // edx = 4096
    code.emit8(0xB8); code.emit32(217);                   // SYS_getdents64
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
    code.emit8(0x0F); code.emit8(0x8E); size_t jLdClose = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6); // r14 = nread
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xFF); // r15 = pos = 0
    size_t lLdEntry = code.offset();
    code.emit8(0x4D); code.emit8(0x39); code.emit8(0xF7); // cmp r15, r14
    code.emit8(0x0F); code.emit8(0x8D); size_t jLdNextBuf = code.offset(); code.emit32(0);
    code.emit8(0x4A); code.emit8(0x8D); code.emit8(0x1C); code.emit8(0x3C); // rbx = rsp + r15
    code.emit8(0x0F); code.emit8(0xB7); code.emit8(0x4B); code.emit8(16);   // rcx = uint16 d_reclen
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);                   // test rcx, rcx
    code.emit8(0x0F); code.emit8(0x84); size_t jLdBad0 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xF9); code.emit8(19);   // cmp rcx, 19
    code.emit8(0x0F); code.emit8(0x82); size_t jLdBad1 = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF8);                   // rax = r15
    code.emit8(0x48); code.emit8(0x01); code.emit8(0xC8);                   // rax += rcx
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xF0);                   // cmp rax, r14
    code.emit8(0x0F); code.emit8(0x87); size_t jLdBad2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x01); code.emit8(0xCF);                   // r15 += rcx (reclen)
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x5B); code.emit8(19);   // rbx = d_name
    code.emit8(0x80); code.emit8(0x3B); code.emit8('.');
    code.emit8(0x0F); code.emit8(0x85); size_t jLdKeep0 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0x7B); code.emit8(1); code.emit8(0);
    code.emit8(0x0F); code.emit8(0x84); size_t jLdSkip0 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0x7B); code.emit8(1); code.emit8('.');
    code.emit8(0x0F); code.emit8(0x85); size_t jLdKeep1 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0x7B); code.emit8(2); code.emit8(0);
    code.emit8(0x0F); code.emit8(0x84); size_t jLdSkip1 = code.offset(); code.emit32(0);
    code.patchRel32(jLdKeep0, code.offset());
    code.patchRel32(jLdKeep1, code.offset());
    code.emit8(0x31); code.emit8(0xC9);
    size_t lLdLen = code.offset();
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x0B); code.emit8(0);
    code.emit8(0x0F); code.emit8(0x84); size_t jLdLenDone = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); code.emit32(static_cast<uint32_t>(static_cast<int32_t>(lLdLen - (code.offset() + 4))));
    code.patchRel32(jLdLenDone, code.offset());
    code.emit8(0x51);                                     // push len
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x79); code.emit8(16); // rdi = len + 16
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x59);                                     // pop rcx = len
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x50); code.emit8(16); // rdx = rax + 16
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x10); // [rax] = data ptr
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x48); code.emit8(8); // [rax+8] = len
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xD7); // rdi = dst
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDE); // rsi = name
    code.emit8(0xF3); code.emit8(0xA4);                   // rep movsb
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7); // rdi = out arr
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = StrObj*
    code.emitRel32Call(stubs.arrPush);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = out arr
    code.patchRel32(jLdSkip0, code.offset());
    code.patchRel32(jLdSkip1, code.offset());
    code.emit8(0xE9); code.emit32(static_cast<uint32_t>(static_cast<int32_t>(lLdEntry - (code.offset() + 4))));
    code.patchRel32(jLdBad0, code.offset());
    code.patchRel32(jLdBad1, code.offset());
    code.patchRel32(jLdBad2, code.offset());
    code.patchRel32(jLdNextBuf, code.offset());
    code.emit8(0xE9); code.emit32(static_cast<uint32_t>(static_cast<int32_t>(lLdRead - (code.offset() + 4))));
    code.patchRel32(jLdClose, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF); // rdi = fd
    code.emit8(0xB8); code.emit32(3);                     // SYS_close
    code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jLdNoOpen, code.offset());
    // Insertion sort out array lexicographically by name bytes
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x2C); code.emit8(0x24); // r13 = out->len
    code.emit8(0x41); code.emit8(0xBE); code.emit32(1);                   // r14 = i = 1
    size_t lLdSortOuter = code.offset();
    code.emit8(0x4D); code.emit8(0x39); code.emit8(0xEE);                 // cmp r14, r13
    code.emit8(0x0F); code.emit8(0x83); size_t jLdSortDone = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // rax = data
    code.emit8(0x4E); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0xF0); // r15 = data[i]
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF3);                 // rbx = j = i
    size_t lLdSortInner = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xDB);                 // test rbx, rbx
    code.emit8(0x0F); code.emit8(0x84); size_t jLdSortPlace = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x43); code.emit8(0xFF); // rax = j - 1
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(16); // rcx = data
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0xC1); // rdi = data[j-1]
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFE);                 // rsi = key
    code.emitRel32Call(strCmpStub);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xF8); code.emit8(0);   // cmp rax, 0
    code.emit8(0x0F); code.emit8(0x8E); size_t jLdSortPlace2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(16); // rcx = data
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x43); code.emit8(0xFF); // rax = j - 1
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x14); code.emit8(0xC1); // rdx = data[j-1]
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x14); code.emit8(0xD9); // data[j] = rdx
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xCB);                 // dec rbx
    code.emit8(0xE9); code.emit32(static_cast<uint32_t>(static_cast<int32_t>(lLdSortInner - (code.offset() + 4))));
    code.patchRel32(jLdSortPlace, code.offset());
    code.patchRel32(jLdSortPlace2, code.offset());
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(16); // rcx = data
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x3C); code.emit8(0xD9); // data[j] = key
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6);                 // inc r14
    code.emit8(0xE9); code.emit32(static_cast<uint32_t>(static_cast<int32_t>(lLdSortOuter - (code.offset() + 4))));
    code.patchRel32(jLdSortDone, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0); // rax = out arr
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(4096);
    code.emit8(0x41); code.emit8(0x5F);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5B);
    code.emit8(0x5D); code.emit8(0xC3);

    // mathRoot(rdi=xs, rsi=ys) -> rax=IEEE754 double (linear interpolation of first sign change)
    stubs.mathRoot = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F);                   // rcx = len
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7F); code.emit8(16);   // rdi = xs->data
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x76); code.emit8(16);   // rsi = ys->data
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0); // xmm0 = 0
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xF9); code.emit8(2);
    code.emit8(0x0F); code.emit8(0x8C); size_t jRtNone = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC9);                   // rcx = len - 1
    code.emit8(0x31); code.emit8(0xC0);                                     // i = 0
    size_t rtL = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
    code.emit8(0x0F); code.emit8(0x83); size_t jRtNone2 = code.offset(); code.emit32(0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x0C); code.emit8(0xC6); // xmm1 = y0
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x54); code.emit8(0xC6); code.emit8(8); // xmm2 = y1
    // if y0 == 0 return x0
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xDB);
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x2E); code.emit8(0xCB);
    code.emit8(0x0F); code.emit8(0x84); size_t jRtHit0 = code.offset(); code.emit32(0);
    // if y1 == 0 return x1
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x2E); code.emit8(0xD3);
    code.emit8(0x0F); code.emit8(0x84); size_t jRtHit1 = code.offset(); code.emit32(0);
    // sign change if (y0 < 0 && y1 > 0) || (y0 > 0 && y1 < 0) -> y0 * y1 < 0
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x28); code.emit8(0xE1);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xE2);
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x2E); code.emit8(0xE3);
    code.emit8(0x0F); code.emit8(0x82); size_t jRtCross = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    code.emit8(0xE9); size_t jRtB = code.offset(); code.emit32(0);
    code.patchRel32(jRtB, rtL);
    // Hit x0
    code.patchRel32(jRtHit0, code.offset());
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0xC7);
    code.emit8(0xE9); size_t jRtEnd1 = code.offset(); code.emit32(0);
    // Hit x1
    code.patchRel32(jRtHit1, code.offset());
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x44); code.emit8(0xC7); code.emit8(8);
    code.emit8(0xE9); size_t jRtEnd2 = code.offset(); code.emit32(0);
    // Linear interp: x0 - y0 * (x1 - x0) / (y1 - y0)
    code.patchRel32(jRtCross, code.offset());
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0xC7); // xmm0 = x0
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x5C); code.emit8(0xC7); code.emit8(8); // xmm3 = x1
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0xD8); // x1 - x0
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xD9); // * y0
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0xD1); // y1 - y0
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xDA); // / (y1 - y0)
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0xC3); // x0 - ...
    code.patchRel32(jRtNone, code.offset());
    code.patchRel32(jRtNone2, code.offset());
    code.patchRel32(jRtEnd1, code.offset());
    code.patchRel32(jRtEnd2, code.offset());
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x7E); code.emit8(0xC0); // movq rax, xmm0
    code.emit8(0xC3);

    // mathDft(rdi=re, rsi=im, rdx=inverse) -> rax=MapObj* {"re": outRe, "im": outIm}
    stubs.mathDft = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(64);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = re
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = im
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xD6); // r14 = inverse
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0x24); // r15 = N
    // outRe = arrAlloc(N) -> [rbp-8]
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x45); code.emit8(0xF8);
    // outIm = arrAlloc(N) -> [rbp-16]
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x45); code.emit8(0xF0);
    // Store sign*2*pi/N in [rbp-24]
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x84); size_t jDfZero = code.offset(); code.emit32(0);
    double twoPi = 6.28318530717958647692;
    uint64_t tpBits = 0; std::memcpy(&tpBits, &twoPi, 8);
    code.emit8(0x48); code.emit8(0xB8); code.emit64(tpBits);
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x85); size_t jDfInvSign = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xB9); code.emit64(0x8000000000000000ULL);
    code.emit8(0x48); code.emit8(0x31); code.emit8(0xC8);
    code.patchRel32(jDfInvSign, code.offset());
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC0); // xmm0 = +/-2pi
    code.emit8(0xF2); code.emit8(0x49); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xCF); // xmm1 = N
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xC1);                   // xmm0 /= N
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x45); code.emit8(0xE8); // [rbp-24] = baseAngle
    // k = 0 (rbx)
    code.emit8(0x31); code.emit8(0xDB);
    size_t dfK = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xFB);
    code.emit8(0x0F); code.emit8(0x83); size_t jDfDone = code.offset(); code.emit32(0);
    // sumRe = 0 ([rbp-32]), sumIm = 0 ([rbp-40])
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x45); code.emit8(0xE0); code.emit32(0);
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x45); code.emit8(0xD8); code.emit32(0);
    code.emit8(0x31); code.emit8(0xC9); // n = 0 (rcx)
    size_t dfN = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xF9);
    code.emit8(0x0F); code.emit8(0x83); size_t jDfNDone = code.offset(); code.emit32(0);
    // angle = baseAngle * double(k * n)
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xD8);
    code.emit8(0x48); code.emit8(0x0F); code.emit8(0xAF); code.emit8(0xC1);
    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0x45); code.emit8(0xE8);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x45); code.emit8(0xD0); // [rbp-48] = angle
    // x87 fsincos: pushes sin, then cos
    code.emit8(0xDD); code.emit8(0x45); code.emit8(0xD0); // fld angle
    code.emit8(0xD9); code.emit8(0xFB);                   // fsincos
    code.emit8(0xDD); code.emit8(0x5D); code.emit8(0xC8); // fstp [rbp-56] = cos
    code.emit8(0xDD); code.emit8(0x5D); code.emit8(0xC0); // fstp [rbp-64] = sin
    // Load re[n] -> xmm0, im[n] -> xmm1, cos -> xmm2, sin -> xmm3
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0xC8);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x45); code.emit8(16);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x0C); code.emit8(0xC8);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x55); code.emit8(0xC8);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x5D); code.emit8(0xC0);
    // sumRe += re*c - im*s
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x28); code.emit8(0xE0); // xmm4 = re
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xE2); // re*c
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x28); code.emit8(0xE9); // xmm5 = im
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xEB); // im*s
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0xE5); // re*c - im*s
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0x65); code.emit8(0xE0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x65); code.emit8(0xE0);
    // sumIm += re*s + im*c
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC3); // re*s
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xCA); // im*c
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xC1); // re*s + im*c
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0x45); code.emit8(0xD8);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x45); code.emit8(0xD8);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jDfNB = code.offset(); code.emit32(0);
    code.patchRel32(jDfNB, dfN);
    code.patchRel32(jDfNDone, code.offset());
    // Scale by 1/N if inverse
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x45); code.emit8(0xE0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x4D); code.emit8(0xD8);
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x84); size_t jDfNoScale = code.offset(); code.emit32(0);
    code.emit8(0xF2); code.emit8(0x49); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xD7);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xC2);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xCA);
    code.patchRel32(jDfNoScale, code.offset());
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x45); code.emit8(0xF8);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x40); code.emit8(16);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x04); code.emit8(0xD8);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x45); code.emit8(0xF0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x40); code.emit8(16);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x0C); code.emit8(0xD8);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9); size_t jDfKB = code.offset(); code.emit32(0);
    code.patchRel32(jDfKB, dfK);
    code.patchRel32(jDfDone, code.offset());
    code.patchRel32(jDfZero, code.offset());
    // Build MapObj {"re": outRe, "im": outIm}
    code.emitRel32Call(stubs.mapAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = map
    emitHeapConstStr("re", 2);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x55); code.emit8(0xF8);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    emitHeapConstStr("im", 2);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x55); code.emit8(0xF0);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(64);
    code.emit8(0x5D); code.emit8(0xC3);

    // sysParseArgs(rdi=argsArr) -> rax=MapObj* {"positionals": arr, "flags": map}
    stubs.sysParseArgs = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = argsArr
    code.emit8(0x31); code.emit8(0xFF);
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = positionals
    code.emitRel32Call(stubs.mapAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6); // r14 = flags
    code.emit8(0x31); code.emit8(0xDB);                   // rbx = i = 0
    size_t paL = code.offset();
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x1C); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0x83); size_t jPaD = code.offset(); code.emit32(0);
    // arg = argsArr->data[i] -> r15
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x4E); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0xD8);
    // Starts with "--"?
    code.emit8(0x49); code.emit8(0x83); code.emit8(0x7F); code.emit8(8); code.emit8(2);
    code.emit8(0x0F); code.emit8(0x82); size_t jPaPos = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x07);
    code.emit8(0x66); code.emit8(0x81); code.emit8(0x38); code.emit8('-'); code.emit8('-');
    code.emit8(0x0F); code.emit8(0x85); size_t jPaPos2 = code.offset(); code.emit32(0);
    // stripped = strSubstr(arg, 2, arg->len)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emit8(0xBE); code.emit32(2);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x57); code.emit8(8);
    code.emitRel32Call(stubs.strSubstr);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7); // r15 = stripped
    // eqIdx = strIndexOf(stripped, "=")
    emitHeapConstStr("=", 1);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emitRel32Call(stubs.strIndexOf);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jPaBool = code.offset(); code.emit32(0);
    code.emit8(0x50); // push eqIdx
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emit8(0x31); code.emit8(0xF6);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2);
    code.emitRel32Call(stubs.strSubstr); // key
    code.emit8(0x59); // pop eqIdx
    code.emit8(0x50); // push key
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x71); code.emit8(1); // eqIdx + 1
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x57); code.emit8(8);
    code.emitRel32Call(stubs.strSubstr); // val
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = val
    code.emit8(0x48); code.emit8(0xD1); code.emit8(0xE2); // rdx <<= 1
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xCA); code.emit8(1); // rdx |= 1
    code.emit8(0x5E);                                     // rsi = key
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7); // rdi = flags
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    code.emit8(0xE9); size_t jPaNext1 = code.offset(); code.emit32(0);
    code.patchRel32(jPaBool, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFE);
    code.emit8(0xBA); code.emit32(2);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    code.emit8(0xE9); size_t jPaNext2 = code.offset(); code.emit32(0);
    code.patchRel32(jPaPos, code.offset());
    code.patchRel32(jPaPos2, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFE);
    code.emitRel32Call(stubs.arrPush);
    code.patchRel32(jPaNext1, code.offset());
    code.patchRel32(jPaNext2, code.offset());
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9); size_t jPaB = code.offset(); code.emit32(0);
    code.patchRel32(jPaB, paL);
    code.patchRel32(jPaD, code.offset());
    // Build {"positionals": r13, "flags": r14}
    code.emitRel32Call(stubs.mapAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7); // r15 = out map
    emitHeapConstStr("positionals", 11);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEA);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    emitHeapConstStr("flags", 5);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF2);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF8);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // sysParseCommand(rdi=argsArr, rsi=specsMap) -> rax=MapObj*
    // {"command": str, "args": arr, "flags": map, "help": bool, "known": bool, "error": str}
    auto modrmDisp = [&](int disp, int reg) -> uint8_t {
        if (disp >= -128 && disp <= 127) {
            code.emit8(static_cast<uint8_t>(0x45 | ((reg & 7) << 3)));
            code.emit8(static_cast<uint8_t>(disp & 0xFF));
            return 0;
        }
        code.emit8(static_cast<uint8_t>(0x85 | ((reg & 7) << 3)));
        code.emit32(static_cast<uint32_t>(disp));
        return 1;
    };
    auto ld = [&](int disp, int reg) {
        code.emit8(reg >= 8 ? 0x4C : 0x48);
        code.emit8(0x8B);
        modrmDisp(disp, reg);
    };
    auto st = [&](int disp, int reg) {
        code.emit8(reg >= 8 ? 0x4C : 0x48);
        code.emit8(0x89);
        modrmDisp(disp, reg);
    };
    auto stImm = [&](int disp, uint32_t imm) {
        code.emit8(0x48); code.emit8(0xC7);
        if (disp >= -128 && disp <= 127) {
            code.emit8(0x45);
            code.emit8(static_cast<uint8_t>(disp & 0xFF));
        } else {
            code.emit8(0x85);
            code.emit32(static_cast<uint32_t>(disp));
        }
        code.emit32(imm);
    };
    auto jmp = [&]() -> size_t {
        code.emit8(0xE9); size_t o = code.offset(); code.emit32(0); return o;
    };
    auto jcc = [&](uint8_t cc) -> size_t {
        code.emit8(0x0F); code.emit8(cc); size_t o = code.offset(); code.emit32(0); return o;
    };
    auto jmpBack = [&](size_t target) {
        code.emit8(0xE9);
        code.emit32(static_cast<uint32_t>(static_cast<int32_t>(target - (code.offset() + 4))));
    };
    auto setFlagBool = [&](bool val) {
        ld(-64, 7);
        code.emit8(0x56); // push rsi (key)
        code.emit8(0xBA); code.emit32(1);
        code.emitRel32Call(stubs.mapHas);
        code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
        size_t jNoExist = jcc(0x84);
        ld(-64, 7);
        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24); // rsi = [rsp]
        code.emit8(0xBA); code.emit32(1);
        code.emitRel32Call(stubs.mapGet);
        code.emit8(0xA8); code.emit8(1); // existing string values are tagged with low bit 1
        size_t jIsString = jcc(0x85);
        code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(8); // pop key
        size_t jDone1 = jmp();
        code.patchRel32(jNoExist, code.offset());
        ld(-64, 7);
        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24); // rsi = [rsp]
        code.emit8(0xBA); code.emit32(val ? 2 : 0);
        code.emit8(0xB9); code.emit32(1);
        code.emitRel32Call(stubs.mapSet);
        code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(8); // pop key
        size_t jDone2 = jmp();
        code.patchRel32(jIsString, code.offset());
        code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(8); // pop key (string skip)
        code.patchRel32(jDone1, code.offset());
        code.patchRel32(jDone2, code.offset());
    };

    stubs.sysParseCommand = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x53);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(184);
    st(-48, 6);   // specsMap
    st(-56, 7);   // rawArgs
    code.emitRel32Call(stubs.mapAlloc);
    st(-64, 0);   // flags
    code.emit8(0x31); code.emit8(0xFF);
    code.emitRel32Call(stubs.arrAlloc);
    st(-72, 0);   // argsOut
    code.emit8(0x31); code.emit8(0xFF);
    code.emitRel32Call(stubs.arrAlloc);
    st(-80, 0);   // positionals
    emitHeapConstStr("", 0);
    st(-88, 0);   // command
    emitHeapConstStr("", 0);
    st(-96, 0);   // error
    stImm(-104, 0); // help
    stImm(-112, 0); // known
    stImm(-120, 0); // endOfOptions
    stImm(-128, 0); // i

    size_t lPcLoop = code.offset();
    ld(-128, 3); // rbx = i
    ld(-56, 0);  // rax = rawArgs
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x18); // cmp rbx, [rax]
    size_t jLoopEnd = jcc(0x83); // jae
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16); // rdx = rawArgs->data
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x14); code.emit8(0xDA); // rdx = data[i]
    st(-136, 2); // tok

    ld(-120, 0);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    size_t jEndOptPush = jcc(0x85); // jne

    emitHeapConstStr("--", 2);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    ld(-136, 7);
    code.emitRel32Call(stubs.strEq);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    size_t jNotDashDash = jcc(0x84);
    stImm(-120, 1);
    size_t jNext1 = jmp();
    code.patchRel32(jNotDashDash, code.offset());

    emitHeapConstStr("-h", 2);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    ld(-136, 7);
    code.emitRel32Call(stubs.strEq);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    size_t jHelp1 = jcc(0x85);
    emitHeapConstStr("--help", 6);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    ld(-136, 7);
    code.emitRel32Call(stubs.strEq);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    size_t jHelp2 = jcc(0x85);

    // Long option gate: tok.len > 2 && tok[0]=='-' && tok[1]=='-'
    ld(-136, 2);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0x7A); code.emit8(8); code.emit8(2); // cmp [rdx+8],2
    size_t jNotLong1 = jcc(0x86); // jbe
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x02); // rax=[rdx]
    code.emit8(0x80); code.emit8(0x38); code.emit8('-');
    size_t jNotLong2 = jcc(0x85);
    code.emit8(0x80); code.emit8(0x78); code.emit8(1); code.emit8('-');
    size_t jNotLong3 = jcc(0x85);

    // body = strSubstr(tok, 2, tok.len)
    ld(-136, 7);
    code.emit8(0xBE); code.emit32(2);
    ld(-136, 2);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(8);
    code.emitRel32Call(stubs.strSubstr);
    st(-144, 0); // body
    emitHeapConstStr("=", 1);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    ld(-144, 7);
    code.emitRel32Call(stubs.strIndexOf);
    st(-152, 0); // eq
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    size_t jLongNoEq = jcc(0x88); // js

    // key = body.substr(0, eq)
    ld(-144, 7);
    code.emit8(0x31); code.emit8(0xF6);
    ld(-152, 2);
    code.emitRel32Call(stubs.strSubstr);
    st(-160, 0); // key
    code.emit8(0x48); code.emit8(0x83); code.emit8(0x78); code.emit8(8); code.emit8(0);
    size_t jEqKeyOk = jcc(0x85);
    emitHeapConstStr("Invalid empty option name: ", 27);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    ld(-136, 6);
    code.emitRel32Call(stubs.strConcat);
    st(-96, 0);
    size_t jNext2 = jmp();
    code.patchRel32(jEqKeyOk, code.offset());
    // val = body.substr(eq+1, body.len)
    ld(-144, 7);
    ld(-152, 0);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x70); code.emit8(1); // lea rsi,[rax+1]
    ld(-144, 2);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(8);
    code.emitRel32Call(stubs.strSubstr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = val
    code.emit8(0x48); code.emit8(0xD1); code.emit8(0xE2); // rdx <<= 1
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xCA); code.emit8(1); // rdx |= 1
    ld(-160, 6);
    ld(-64, 7);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    size_t jNext3 = jmp();

    code.patchRel32(jLongNoEq, code.offset());
    // no- prefix test: body.len > 3 && body startswith "no-"
    ld(-144, 2);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0x7A); code.emit8(8); code.emit8(3);
    size_t jNoFlag1 = jcc(0x86); // jbe
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x02);
    code.emit8(0x80); code.emit8(0x38); code.emit8('n');
    size_t jNoFlag2 = jcc(0x85);
    code.emit8(0x80); code.emit8(0x78); code.emit8(1); code.emit8('o');
    size_t jNoFlag3 = jcc(0x85);
    code.emit8(0x80); code.emit8(0x78); code.emit8(2); code.emit8('-');
    size_t jNoFlag4 = jcc(0x85);
    ld(-144, 7);
    code.emit8(0xBE); code.emit32(3);
    ld(-144, 2);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(8);
    code.emitRel32Call(stubs.strSubstr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // key
    setFlagBool(false);
    size_t jNext4 = jmp();
    code.patchRel32(jNoFlag1, code.offset());
    code.patchRel32(jNoFlag2, code.offset());
    code.patchRel32(jNoFlag3, code.offset());
    code.patchRel32(jNoFlag4, code.offset());

    // next-token value consumption
    ld(-128, 1);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1); // inc rcx = i+1
    ld(-56, 0);
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x08); // cmp rcx, [rax]
    size_t jBool1 = jcc(0x83); // jae
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x14); code.emit8(0xCA); // rdx = data[i+1]
    st(-168, 2); // next
    code.emit8(0x48); code.emit8(0x83); code.emit8(0x7A); code.emit8(8); code.emit8(0);
    size_t jBool2 = jcc(0x84); // je
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0A);
    code.emit8(0x80); code.emit8(0x39); code.emit8('-');
    size_t jBool3 = jcc(0x84); // je
    ld(-168, 2);
    code.emit8(0x48); code.emit8(0xD1); code.emit8(0xE2); // rdx <<= 1
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xCA); code.emit8(1); // rdx |= 1
    ld(-144, 6);
    ld(-64, 7);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    ld(-128, 0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    st(-128, 0);
    size_t jNext5 = jmp();
    code.patchRel32(jBool1, code.offset());
    code.patchRel32(jBool2, code.offset());
    code.patchRel32(jBool3, code.offset());
    ld(-144, 6);
    setFlagBool(true);
    size_t jNext6 = jmp();

    // Short flag cluster
    code.patchRel32(jNotLong1, code.offset());
    code.patchRel32(jNotLong2, code.offset());
    code.patchRel32(jNotLong3, code.offset());
    ld(-136, 2);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0x7A); code.emit8(8); code.emit8(1); // cmp len,1
    size_t jPos1 = jcc(0x86); // jbe
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x02);
    code.emit8(0x80); code.emit8(0x38); code.emit8('-');
    size_t jPos2 = jcc(0x85);
    code.emit8(0x80); code.emit8(0x78); code.emit8(1); code.emit8('-');
    size_t jPos3 = jcc(0x84);
    stImm(-176, 1); // j = 1
    size_t lPcShort = code.offset();
    ld(-176, 0);
    ld(-136, 2);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x4A); code.emit8(8);
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8); // cmp rax, rcx
    size_t jShortDone = jcc(0x8D); // jge
    ld(-136, 7);
    ld(-176, 6);
    ld(-176, 2);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC2); // inc rdx
    code.emitRel32Call(stubs.strSubstr);
    st(-160, 0); // chStr
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x08);
    code.emit8(0x80); code.emit8(0x39); code.emit8('h');
    size_t jNotH = jcc(0x85);
    stImm(-104, 1);
    code.patchRel32(jNotH, code.offset());
    ld(-160, 6);
    setFlagBool(true);
    ld(-176, 0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0); // inc rax
    st(-176, 0);
    jmpBack(lPcShort);
    code.patchRel32(jShortDone, code.offset());
    size_t jNext7 = jmp();

    // Exact help flags
    code.patchRel32(jHelp1, code.offset());
    code.patchRel32(jHelp2, code.offset());
    stImm(-104, 1);
    emitHeapConstStr("help", 4);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = "help"
    setFlagBool(true);
    size_t jNext8 = jmp();

    // Positional push
    size_t lPushPos = code.offset();
    code.patchRel32(jEndOptPush, lPushPos);
    code.patchRel32(jPos1, lPushPos);
    code.patchRel32(jPos2, lPushPos);
    code.patchRel32(jPos3, lPushPos);
    ld(-80, 7);
    ld(-136, 6);
    code.emitRel32Call(stubs.arrPush);
    st(-80, 0);

    size_t lPcNext = code.offset();
    code.patchRel32(jNext1, lPcNext);
    code.patchRel32(jNext2, lPcNext);
    code.patchRel32(jNext3, lPcNext);
    code.patchRel32(jNext4, lPcNext);
    code.patchRel32(jNext5, lPcNext);
    code.patchRel32(jNext6, lPcNext);
    code.patchRel32(jNext7, lPcNext);
    code.patchRel32(jNext8, lPcNext);
    ld(-128, 0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    st(-128, 0);
    jmpBack(lPcLoop);
    code.patchRel32(jLoopEnd, code.offset());

    // Extract command and args from positionals
    ld(-80, 0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0x38); code.emit8(0); // cmp qword [rax],0
    size_t jNoPos = jcc(0x84);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x48); code.emit8(16);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x11);
    st(-88, 2); // command
    stImm(-176, 1); // j = 1
    size_t lArgsLoop = code.offset();
    ld(-176, 0);
    ld(-80, 2);
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x02); // cmp rax, [rdx]
    size_t jArgsDone = jcc(0x83);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x4A); code.emit8(16);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x34); code.emit8(0xC1);
    ld(-72, 7);
    code.emitRel32Call(stubs.arrPush);
    st(-72, 0);
    ld(-176, 0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    st(-176, 0);
    jmpBack(lArgsLoop);
    code.patchRel32(jArgsDone, code.offset());
    ld(-88, 6);
    ld(-48, 7);
    code.emit8(0xBA); code.emit32(1);
    code.emitRel32Call(stubs.mapHas);
    st(-112, 0); // known
    ld(-112, 0);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    size_t jUnk1 = jcc(0x85);
    ld(-104, 0);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    size_t jUnk2 = jcc(0x85);
    ld(-96, 0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0x78); code.emit8(8); code.emit8(0);
    size_t jUnk3 = jcc(0x85);
    ld(-48, 0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0x38); code.emit8(0);
    size_t jUnk4 = jcc(0x84);
    emitHeapConstStr("Unknown command: ", 17);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    ld(-88, 6);
    code.emitRel32Call(stubs.strConcat);
    st(-96, 0);

    size_t lBuild = code.offset();
    code.patchRel32(jNoPos, lBuild);
    code.patchRel32(jUnk1, lBuild);
    code.patchRel32(jUnk2, lBuild);
    code.patchRel32(jUnk3, lBuild);
    code.patchRel32(jUnk4, lBuild);
    code.emitRel32Call(stubs.mapAlloc);
    st(-168, 0); // out map
    auto fieldRaw = [&](const char* k, size_t kl, int slot) {
        emitHeapConstStr(k, kl);
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
        ld(-168, 7);
        ld(slot, 2);
        code.emit8(0xB9); code.emit32(1);
        code.emitRel32Call(stubs.mapSet);
    };
    fieldRaw("command", 7, -88);
    fieldRaw("args", 4, -72);
    fieldRaw("flags", 5, -64);
    fieldRaw("help", 4, -104);
    fieldRaw("known", 5, -112);
    fieldRaw("error", 5, -96);
    ld(-168, 0);
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(184);
    code.emit8(0x41); code.emit8(0x5F);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5B);
    code.emit8(0x5D); code.emit8(0xC3);

    // sysFormatHelp(rdi=appName, rsi=desc, rdx=specsMap) -> rax=StrObj*
    stubs.sysFormatHelp = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x53);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(88);
    st(-48, 7); // appName
    st(-56, 6); // desc
    st(-64, 2); // specsMap
    auto fhAppendLit = [&](const char* lit, size_t n) {
        emitHeapConstStr(lit, n);
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xDF);
        code.emitRel32Call(stubs.strConcat);
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC3);
    };
    auto fhAppendStr = [&](int slot) {
        ld(slot, 6);
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xDF);
        code.emitRel32Call(stubs.strConcat);
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC3);
    };
    ld(-48, 3); // rbx = appName
    ld(-56, 0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0x78); code.emit8(8); code.emit8(0);
    size_t jFhNoDesc = jcc(0x84);
    fhAppendLit(" - ", 3);
    fhAppendStr(-56);
    code.patchRel32(jFhNoDesc, code.offset());
    fhAppendLit("\n\nUsage:\n  ", 11);
    fhAppendStr(-48);
    fhAppendLit(" <command> [arguments] [options]\n", 33);

    ld(-64, 0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0x38); code.emit8(0);
    size_t jFhNoCmds = jcc(0x84);
    ld(-64, 7);
    code.emitRel32Call(stubs.mapKeys);
    st(-72, 0); // names array
    // len -> slot -120
    ld(-72, 0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x08);
    st(-120, 1);
    // insertion sort names
    stImm(-104, 1); // i = 1
    size_t lFhSortOuter = code.offset();
    ld(-104, 0);
    ld(-120, 1);
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8); // cmp rax, rcx
    size_t jFhSortDone = jcc(0x83);
    ld(-72, 2);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(16);
    ld(-104, 0);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0xC2); // r15 = data[i]
    st(-88, 15); // key/name
    ld(-104, 0);
    st(-112, 0); // j = i
    size_t lFhSortInner = code.offset();
    ld(-112, 0);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    size_t jFhPlace = jcc(0x84);
    ld(-72, 2);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(16);
    ld(-112, 0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC8); // dec rax
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0xC2); // rdi=data[j-1]
    ld(-88, 6);
    code.emitRel32Call(strCmpStub);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xF8); code.emit8(0);
    size_t jFhPlace2 = jcc(0x8E); // jle
    ld(-72, 2);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(16);
    ld(-112, 0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC8);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0xC2); // rcx=data[j-1]
    ld(-112, 0);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x0C); code.emit8(0xC2); // data[j]=rcx
    ld(-112, 0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC8);
    st(-112, 0);
    jmpBack(lFhSortInner);
    code.patchRel32(jFhPlace, code.offset());
    code.patchRel32(jFhPlace2, code.offset());
    ld(-72, 2);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(16);
    ld(-112, 0);
    ld(-88, 1);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x0C); code.emit8(0xC2); // data[j]=key
    ld(-104, 0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    st(-104, 0);
    jmpBack(lFhSortOuter);
    code.patchRel32(jFhSortDone, code.offset());

    // maxLen
    stImm(-80, 0);
    stImm(-104, 0);
    size_t lFhMax = code.offset();
    ld(-104, 0);
    ld(-120, 1);
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
    size_t jFhMaxDone = jcc(0x83);
    ld(-72, 2);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(16);
    ld(-104, 0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0xC2); // name
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x49); code.emit8(8); // len
    ld(-80, 0);
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC1); // cmp rcx, rax
    size_t jFhMaxNext = jcc(0x86); // jbe
    st(-80, 1);
    code.patchRel32(jFhMaxNext, code.offset());
    ld(-104, 0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    st(-104, 0);
    jmpBack(lFhMax);
    code.patchRel32(jFhMaxDone, code.offset());

    fhAppendLit("\nCommands:\n", 11);
    stImm(-104, 0);
    size_t lFhList = code.offset();
    ld(-104, 0);
    ld(-120, 1);
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
    size_t jFhListDone = jcc(0x83);
    ld(-72, 2);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(16);
    ld(-104, 0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0xC2);
    st(-88, 1); // name
    fhAppendLit("  ", 2);
    fhAppendStr(-88);
    ld(-80, 0);
    ld(-88, 2);
    code.emit8(0x48); code.emit8(0x2B); code.emit8(0x42); code.emit8(8); // sub rax, [rdx+8]
    st(-96, 0); // pad
    size_t lFhPad = code.offset();
    ld(-96, 0);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    size_t jFhPadDone = jcc(0x8E); // jle
    fhAppendLit(" ", 1);
    ld(-96, 0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC8);
    st(-96, 0);
    jmpBack(lFhPad);
    code.patchRel32(jFhPadDone, code.offset());
    fhAppendLit("  ", 2);
    ld(-64, 7);
    ld(-88, 6);
    code.emit8(0xBA); code.emit32(1);
    code.emitRel32Call(stubs.mapGet);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    size_t jFhHaveVal = jcc(0x85);
    emitHeapConstStr("", 0);
    code.patchRel32(jFhHaveVal, code.offset());
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDF);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC3);
    fhAppendLit("\n", 1);
    ld(-104, 0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    st(-104, 0);
    jmpBack(lFhList);
    code.patchRel32(jFhListDone, code.offset());

    code.patchRel32(jFhNoCmds, code.offset());
    fhAppendLit("\nOptions:\n  -h, --help  Show this help message\n", 47);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xD8); // rax = rbx
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(88);
    code.emit8(0x41); code.emit8(0x5F);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5B);
    code.emit8(0x5D); code.emit8(0xC3);

    // sysCapture(rdi=cmd(StrObj*), rsi=argsArr(ArrObj*)) -> rax=MapObj* {"exitCode","stdout","stderr"}
    stubs.sysCapture = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(32);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = cmd
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = argsArr
    // Convert cmd -> cstr (r14)
    code.emitRel32Call(stubs.toCStr);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6); // r14 = ccmd
    // Allocate argv = (argsArr->len + 2) * 8 bytes -> r15
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x7D); code.emit8(0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC7); code.emit8(2);
    code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE7); code.emit8(3);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7); // r15 = argv
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x37); // argv[0] = ccmd
    code.emit8(0x31); code.emit8(0xDB);
    size_t caL = code.offset();
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x5D); code.emit8(0);
    code.emit8(0x0F); code.emit8(0x83); size_t jCaD = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x45); code.emit8(16);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0xD8);
    code.emitRel32Call(stubs.toCStr);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x44); code.emit8(0xDF); code.emit8(8); // argv[i+1] = carg
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9); size_t jCaB = code.offset(); code.emit32(0);
    code.patchRel32(jCaB, caL);
    code.patchRel32(jCaD, code.offset());
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0x44); code.emit8(0xDF); code.emit8(8); code.emit32(0); // argv[n+1] = NULL
    // pipe2(&fds at [rbp-8], 0)
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x7D); code.emit8(0xF8);
    code.emit8(0x31); code.emit8(0xF6);
    code.emit8(0xB8); code.emit32(293); // SYS_pipe2
    code.emit8(0x0F); code.emit8(0x05);
    // fork()
    code.emit8(0xB8); code.emit32(57); // SYS_fork
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x85); size_t jParent = code.offset(); code.emit32(0);
    // Child: close(fds[0]), dup2(fds[1], 1), close(fds[1]), execve(ccmd, argv, NULL), exit(127)
    code.emit8(0x8B); code.emit8(0x7D); code.emit8(0xF8);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x8B); code.emit8(0x7D); code.emit8(0xFC);
    code.emit8(0xBE); code.emit32(1);
    code.emit8(0xB8); code.emit32(33); code.emit8(0x0F); code.emit8(0x05); // SYS_dup2
    code.emit8(0x8B); code.emit8(0x7D); code.emit8(0xFC);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFE);
    code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0xB8); code.emit32(59); code.emit8(0x0F); code.emit8(0x05); // SYS_execve
    code.emit8(0xBF); code.emit32(127);
    code.emit8(0xB8); code.emit32(60); code.emit8(0x0F); code.emit8(0x05);
    // Parent: save pid in [rbp-16], close(fds[1]), read stdout (up to 64 KB)
    code.patchRel32(jParent, code.offset());
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x45); code.emit8(0xF0);
    code.emit8(0x8B); code.emit8(0x7D); code.emit8(0xFC);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0xBF); code.emit32(65536 + 16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = stdout StrObj*
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x70); code.emit8(16);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x34); code.emit8(0x24);
    code.emit8(0x8B); code.emit8(0x7D); code.emit8(0xF8);
    code.emit8(0xBA); code.emit32(65536);
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0x0F); code.emit8(0x05); // SYS_read
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x89); size_t jCrOk = code.offset(); code.emit32(0);
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jCrOk, code.offset());
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x8B); code.emit8(0x7D); code.emit8(0xF8);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    // wait4(pid, &status at [rbp-24], 0, NULL)
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7D); code.emit8(0xF0);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x75); code.emit8(0xE8);
    code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0xB8); code.emit32(61); code.emit8(0x0F); code.emit8(0x05); // SYS_wait4
    code.emit8(0x8B); code.emit8(0x5D); code.emit8(0xE8);
    code.emit8(0xC1); code.emit8(0xEB); code.emit8(8);
    code.emit8(0x81); code.emit8(0xE3); code.emit32(0xFF); // exitCode = (status >> 8) & 0xFF
    // Build {"exitCode": rbx, "stdout": r12, "stderr": ""}
    code.emitRel32Call(stubs.mapAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = map
    emitHeapConstStr("exitCode", 8);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDA);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    emitHeapConstStr("stdout", 6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE2);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    emitHeapConstStr("", 0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6);
    emitHeapConstStr("stderr", 6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF2);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(32);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // csvParseString(rdi=StrObj*) -> rax=ArrObj* of ArrObj* of StrObj*
    // RFC 4180 quote-aware CSV parser (handles CRLF/LF, "", skips blank lines)
    // -------------------------------------------------------------------------
    stubs.csvParseString = code.offset();
    // push rbp; mov rbp, rsp; push r12-r15; push rbx; sub rsp, 56
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(56);
    // [rbp-48]=ptr, [rbp-56]=len, [rbp-64]=pos, [rbp-72]=fbuf, [rbp-80]=flen, [rbp-88]=inQ, [rbp-96]=row
    // r15 = rows
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x07);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x45); code.emit8(0xD0); // ptr
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x47); code.emit8(8);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x45); code.emit8(0xC8); // len
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x45); code.emit8(0xC0); code.emit32(0); // pos = 0
    // rows = arrAlloc(0)
    code.emit8(0x31); code.emit8(0xFF);
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7); // r15 = rows
    // fbuf = allocBytes(len + 16)
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7D); code.emit8(0xC8);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC7); code.emit8(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x45); code.emit8(0xB8); // fbuf = [rbp-72]

    // Helper lambda: push StrObj*(fbuf, flen) onto row ([rbp-96]), reset flen=0
    auto csvFlushField = [&]() {
        // sz = (16 + flen + 15) & ~15
        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7D); code.emit8(0xB0); // rdi = flen
        code.emit8(0x48); code.emit8(0x83); code.emit8(0xC7); code.emit8(31);
        code.emit8(0x48); code.emit8(0x83); code.emit8(0xE7); code.emit8(0xF0);
        code.emitRel32Call(stubs.allocBytes);                                 // rax = StrObj*
        code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4);                 // r12 = StrObj*
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x50); code.emit8(16); // rdx = data
        code.emit8(0x49); code.emit8(0x89); code.emit8(0x14); code.emit8(0x24); // obj->ptr = data
        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x4D); code.emit8(0xB0); // rcx = flen
        code.emit8(0x49); code.emit8(0x89); code.emit8(0x4C); code.emit8(0x24); code.emit8(8); // obj->len = flen
        // memcpy(data, fbuf, flen)
        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x75); code.emit8(0xB8); // rsi = fbuf
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xD7);                 // rdi = data
        code.emit8(0xF3); code.emit8(0xA4);                                   // rep movsb
        // arrPush(row, StrObj*)
        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7D); code.emit8(0xA0); // rdi = row ([rbp-96])
        code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE6);                 // rsi = StrObj*
        code.emitRel32Call(stubs.arrPush);
        code.emit8(0x48); code.emit8(0xC7); code.emit8(0x45); code.emit8(0xB0); code.emit32(0); // flen = 0
    };

    // Outer loop: while (pos < len)
    size_t csvOuter = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x45); code.emit8(0xC0); // rax = pos
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x45); code.emit8(0xC8); // cmp pos, len
    code.emit8(0x0F); code.emit8(0x83); size_t jCsvDone = code.offset(); code.emit32(0);

    // Skip empty \r or \n
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x5D); code.emit8(0xD0); // rbx = ptr
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x0C); code.emit8(0x03); // cl = ptr[pos]
    code.emit8(0x80); code.emit8(0xF9); code.emit8('\n');
    code.emit8(0x0F); code.emit8(0x84); size_t jCsvSkip1 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0xF9); code.emit8('\r');
    code.emit8(0x0F); code.emit8(0x85); size_t jCsvStartRow = code.offset(); code.emit32(0);
    code.patchRel32(jCsvSkip1, code.offset());
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0x45); code.emit8(0xC0); // pos++
    code.emit8(0xE9); size_t jCsvSkipBack = code.offset(); code.emit32(0);
    code.patchRel32(jCsvSkipBack, csvOuter);

    code.patchRel32(jCsvStartRow, code.offset());
    code.emit8(0x31); code.emit8(0xFF);
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x45); code.emit8(0xA0); // row = [rbp-96]
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x45); code.emit8(0xB0); code.emit32(0); // flen = 0
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x45); code.emit8(0xA8); code.emit32(0); // inQ = 0

    // Inner loop: read row until \n or EOF (outside quotes)
    size_t csvInner = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x45); code.emit8(0xC0); // rax = pos
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x45); code.emit8(0xC8); // cmp pos, len
    code.emit8(0x0F); code.emit8(0x83); size_t jCsvEndRow = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x5D); code.emit8(0xD0); // rbx = ptr
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x0C); code.emit8(0x03); // cl = ptr[pos]
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0x45); code.emit8(0xC0); // pos++
    // if (inQ)
    code.emit8(0x48); code.emit8(0x83); code.emit8(0x7D); code.emit8(0xA8); code.emit8(0);
    code.emit8(0x0F); code.emit8(0x84); size_t jCsvNotInQ = code.offset(); code.emit32(0);
    // inQ == 1
    code.emit8(0x80); code.emit8(0xF9); code.emit8('"');
    code.emit8(0x0F); code.emit8(0x85); size_t jCsvAppendQ = code.offset(); code.emit32(0);
    // check escaped ""
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x45); code.emit8(0xC0);
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x45); code.emit8(0xC8);
    code.emit8(0x0F); code.emit8(0x83); size_t jCsvCloseQ = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x03); code.emit8('"');
    code.emit8(0x0F); code.emit8(0x85); size_t jCsvCloseQ2 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0x45); code.emit8(0xC0); // pos++ (consume 2nd ")
    code.emit8(0xE9); size_t jCsvGoAppendQ = code.offset(); code.emit32(0);
    code.patchRel32(jCsvCloseQ, code.offset());
    code.patchRel32(jCsvCloseQ2, code.offset());
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x45); code.emit8(0xA8); code.emit32(0); // inQ = 0
    code.emit8(0xE9); size_t jCsvNext1 = code.offset(); code.emit32(0);
    code.patchRel32(jCsvNext1, csvInner);
    code.patchRel32(jCsvAppendQ, code.offset());
    code.patchRel32(jCsvGoAppendQ, code.offset());
    // append cl to fbuf[flen++]
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x75); code.emit8(0xB8); // rsi = fbuf
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x55); code.emit8(0xB0); // rdx = flen
    code.emit8(0x88); code.emit8(0x0C); code.emit8(0x16);                   // fbuf[flen] = cl
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0x45); code.emit8(0xB0); // flen++
    code.emit8(0xE9); size_t jCsvNext2 = code.offset(); code.emit32(0);
    code.patchRel32(jCsvNext2, csvInner);

    // inQ == 0
    code.patchRel32(jCsvNotInQ, code.offset());
    code.emit8(0x80); code.emit8(0xF9); code.emit8('"');
    code.emit8(0x0F); code.emit8(0x85); size_t jCsvChkComma = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x45); code.emit8(0xA8); code.emit32(1); // inQ = 1
    code.emit8(0xE9); size_t jCsvNext3 = code.offset(); code.emit32(0);
    code.patchRel32(jCsvNext3, csvInner);

    code.patchRel32(jCsvChkComma, code.offset());
    code.emit8(0x80); code.emit8(0xF9); code.emit8(',');
    code.emit8(0x0F); code.emit8(0x85); size_t jCsvChkCr = code.offset(); code.emit32(0);
    csvFlushField();
    code.emit8(0xE9); size_t jCsvNext4 = code.offset(); code.emit32(0);
    code.patchRel32(jCsvNext4, csvInner);

    code.patchRel32(jCsvChkCr, code.offset());
    code.emit8(0x80); code.emit8(0xF9); code.emit8('\r');
    code.emit8(0x0F); code.emit8(0x84); size_t jCsvNextCr = code.offset(); code.emit32(0);
    code.patchRel32(jCsvNextCr, csvInner);

    code.emit8(0x80); code.emit8(0xF9); code.emit8('\n');
    code.emit8(0x0F); code.emit8(0x84); size_t jCsvEndRowNl = code.offset(); code.emit32(0);

    // regular byte -> fbuf[flen++]
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x75); code.emit8(0xB8);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x55); code.emit8(0xB0);
    code.emit8(0x88); code.emit8(0x0C); code.emit8(0x16);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0x45); code.emit8(0xB0);
    code.emit8(0xE9); size_t jCsvNext5 = code.offset(); code.emit32(0);
    code.patchRel32(jCsvNext5, csvInner);

    // finish row
    code.patchRel32(jCsvEndRow, code.offset());
    code.patchRel32(jCsvEndRowNl, code.offset());
    csvFlushField();
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);                 // rdi = rows
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x75); code.emit8(0xA0); // rsi = row
    code.emitRel32Call(stubs.arrPush);
    code.emit8(0xE9); size_t jCsvOuterBack = code.offset(); code.emit32(0);
    code.patchRel32(jCsvOuterBack, csvOuter);

    code.patchRel32(jCsvDone, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF8); // rax = rows
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(56);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // jsonParseString(rdi=StrObj*) -> rax=MapObj*/ArrObj*/StrObj*/int64
    // Recursive-descent freestanding JSON parser using cursor {ptr, len, pos} in r12.
    // -------------------------------------------------------------------------
    // Internal helper: parseJsonVal(r12=cursor*) -> rax=val
    auto emitSkipWs = [&]() {
        size_t wsL = code.offset();
        code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // rax = pos
        code.emit8(0x49); code.emit8(0x3B); code.emit8(0x44); code.emit8(0x24); code.emit8(8);  // cmp pos, len
        code.emit8(0x0F); code.emit8(0x83); size_t jWsE = code.offset(); code.emit32(0);
        code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);                 // rcx = ptr
        code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x01);                 // dl = ptr[pos]
        code.emit8(0x80); code.emit8(0xFA); code.emit8(' ');
        code.emit8(0x0F); code.emit8(0x84); size_t jWs1 = code.offset(); code.emit32(0);
        code.emit8(0x80); code.emit8(0xFA); code.emit8('\t');
        code.emit8(0x0F); code.emit8(0x84); size_t jWs2 = code.offset(); code.emit32(0);
        code.emit8(0x80); code.emit8(0xFA); code.emit8('\r');
        code.emit8(0x0F); code.emit8(0x84); size_t jWs3 = code.offset(); code.emit32(0);
        code.emit8(0x80); code.emit8(0xFA); code.emit8('\n');
        code.emit8(0x0F); code.emit8(0x85); size_t jWsDone = code.offset(); code.emit32(0);
        code.patchRel32(jWs1, code.offset());
        code.patchRel32(jWs2, code.offset());
        code.patchRel32(jWs3, code.offset());
        code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // pos++
        code.emit8(0xE9); size_t jWsBack = code.offset(); code.emit32(0);
        code.patchRel32(jWsBack, wsL);
        code.patchRel32(jWsE, code.offset());
        code.patchRel32(jWsDone, code.offset());
    };

    // Internal helper: jsonParseStr(r12=cursor*) -> rax=StrObj* (assumes ptr[pos] == '"')
    size_t jsonParseStrOff = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    // pos++ (skip opening quote)
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    // allocate buffer of (len - pos + 16)
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x7C); code.emit8(0x24); code.emit8(8);
    code.emit8(0x49); code.emit8(0x2B); code.emit8(0x7C); code.emit8(0x24); code.emit8(16);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC7); code.emit8(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = buf
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xF6); // r14 = outLen = 0
    size_t jsLoop = code.offset();
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // rax = pos
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83); size_t jJsDone1 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x01); // dl = ptr[pos]
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // pos++
    code.emit8(0x80); code.emit8(0xFA); code.emit8('"');
    code.emit8(0x0F); code.emit8(0x84); size_t jJsDone2 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('\\');
    code.emit8(0x0F); code.emit8(0x85); size_t jJsStore = code.offset(); code.emit32(0);
    // escape sequence
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83); size_t jJsDone3 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x01);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('n');
    code.emit8(0x0F); code.emit8(0x85); size_t jEsT = code.offset(); code.emit32(0);
    code.emit8(0xB2); code.emit8('\n'); code.emit8(0xE9); size_t jEsG1 = code.offset(); code.emit32(0);
    code.patchRel32(jEsT, code.offset());
    code.emit8(0x80); code.emit8(0xFA); code.emit8('t');
    code.emit8(0x0F); code.emit8(0x85); size_t jEsR = code.offset(); code.emit32(0);
    code.emit8(0xB2); code.emit8('\t'); code.emit8(0xE9); size_t jEsG2 = code.offset(); code.emit32(0);
    code.patchRel32(jEsR, code.offset());
    code.emit8(0x80); code.emit8(0xFA); code.emit8('r');
    code.emit8(0x0F); code.emit8(0x85); size_t jEsLit = code.offset(); code.emit32(0);
    code.emit8(0xB2); code.emit8('\r');
    code.patchRel32(jJsStore, code.offset());
    code.patchRel32(jEsG1, code.offset());
    code.patchRel32(jEsG2, code.offset());
    code.patchRel32(jEsLit, code.offset());
    code.emit8(0x43); code.emit8(0x88); code.emit8(0x54); code.emit8(0x35); code.emit8(0x00); // mov [r13+r14], dl
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6);                                   // inc r14
    code.emit8(0xE9); size_t jJsBack = code.offset(); code.emit32(0);
    code.patchRel32(jJsBack, jsLoop);
    code.patchRel32(jJsDone1, code.offset());
    code.patchRel32(jJsDone2, code.offset());
    code.patchRel32(jJsDone3, code.offset());
    code.emit8(0xBF); code.emit32(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x28); // obj->ptr = r13
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x70); code.emit8(8); // obj->len = r14
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x5D); code.emit8(0xC3);

    // jsonParseVal(r12=cursor*) -> rax=val
    size_t jsonParseValOff = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    emitSkipWs();
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83); size_t jJvZero = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x01); // dl = ptr[pos]
    // '"' -> string
    code.emit8(0x80); code.emit8(0xFA); code.emit8('"');
    code.emit8(0x0F); code.emit8(0x85); size_t jJvNotStr = code.offset(); code.emit32(0);
    code.emitRel32Call(jsonParseStrOff);
    code.emit8(0xE9); size_t jJvRet1 = code.offset(); code.emit32(0);
    // '{' -> map
    code.patchRel32(jJvNotStr, code.offset());
    code.emit8(0x80); code.emit8(0xFA); code.emit8('{');
    code.emit8(0x0F); code.emit8(0x85); size_t jJvNotObj = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // skip '{'
    code.emitRel32Call(stubs.mapAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = map
    size_t jObjL = code.offset();
    emitSkipWs();
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83); size_t jObjD1 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x01); code.emit8('}');
    code.emit8(0x0F); code.emit8(0x84); size_t jObjD2 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x01); code.emit8(',');
    code.emit8(0x0F); code.emit8(0x85); size_t jObjNoComma = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    emitSkipWs();
    code.patchRel32(jObjNoComma, code.offset());
    code.emitRel32Call(jsonParseStrOff);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6); // r14 = key
    emitSkipWs();
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83); size_t jObjD3 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x01); code.emit8(':');
    code.emit8(0x0F); code.emit8(0x85); size_t jObjNoCol = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.patchRel32(jObjNoCol, code.offset());
    code.emitRel32Call(jsonParseValOff);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF); // rdi = map
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF6); // rsi = key
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = val
    code.emit8(0xB9); code.emit32(1);                     // rcx = isStrKey
    code.emitRel32Call(stubs.mapSet);
    code.emit8(0xE9); size_t jObjBack = code.offset(); code.emit32(0);
    code.patchRel32(jObjBack, jObjL);
    code.patchRel32(jObjD2, code.offset());
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // skip '}'
    code.patchRel32(jObjD1, code.offset());
    code.patchRel32(jObjD3, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8); // rax = map
    code.emit8(0xE9); size_t jJvRet2 = code.offset(); code.emit32(0);
    // '[' -> array
    code.patchRel32(jJvNotObj, code.offset());
    code.emit8(0x80); code.emit8(0xFA); code.emit8('[');
    code.emit8(0x0F); code.emit8(0x85); size_t jJvNotArr = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // skip '['
    code.emit8(0x31); code.emit8(0xFF);
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = arr
    size_t jArrL = code.offset();
    emitSkipWs();
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83); size_t jArrD1 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x01); code.emit8(']');
    code.emit8(0x0F); code.emit8(0x84); size_t jArrD2 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x01); code.emit8(',');
    code.emit8(0x0F); code.emit8(0x85); size_t jArrNoC = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.patchRel32(jArrNoC, code.offset());
    code.emitRel32Call(jsonParseValOff);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.arrPush);
    code.emit8(0xE9); size_t jJsonArrBack = code.offset(); code.emit32(0);
    code.patchRel32(jJsonArrBack, jArrL);
    code.patchRel32(jArrD2, code.offset());
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.patchRel32(jArrD1, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0xE9); size_t jJvRet3 = code.offset(); code.emit32(0);
    // 't' -> 1, pos += 4
    code.patchRel32(jJvNotArr, code.offset());
    code.emit8(0x80); code.emit8(0xFA); code.emit8('t');
    code.emit8(0x0F); code.emit8(0x85); size_t jJvNotT = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x83); code.emit8(0x44); code.emit8(0x24); code.emit8(16); code.emit8(4);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xE9); size_t jJvRet4 = code.offset(); code.emit32(0);
    // 'f' -> 0, pos += 5
    code.patchRel32(jJvNotT, code.offset());
    code.emit8(0x80); code.emit8(0xFA); code.emit8('f');
    code.emit8(0x0F); code.emit8(0x85); size_t jJvNotF = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x83); code.emit8(0x44); code.emit8(0x24); code.emit8(16); code.emit8(5);
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xE9); size_t jJvRet5 = code.offset(); code.emit32(0);
    // 'n' -> 0, pos += 4
    code.patchRel32(jJvNotF, code.offset());
    code.emit8(0x80); code.emit8(0xFA); code.emit8('n');
    code.emit8(0x0F); code.emit8(0x85); size_t jJvNum = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x83); code.emit8(0x44); code.emit8(0x24); code.emit8(16); code.emit8(4);
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xE9); size_t jJvRet6 = code.offset(); code.emit32(0);
    // number: optional '-', digits, skip optional .frac/exp
    code.patchRel32(jJvNum, code.offset());
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xED); // r13 = sign = 0
    code.emit8(0x31); code.emit8(0xDB);                   // rbx = acc = 0
    code.emit8(0x80); code.emit8(0xFA); code.emit8('-');
    code.emit8(0x0F); code.emit8(0x85); size_t jNumL = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0xBD); code.emit32(1);   // sign = 1
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    size_t numLoop = code.offset();
    code.patchRel32(jNumL, numLoop);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83); size_t jNumD1 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x01);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('0');
    code.emit8(0x0F); code.emit8(0x82); size_t jNumD2 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('9');
    code.emit8(0x0F); code.emit8(0x87); size_t jNumD3 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x6B); code.emit8(0xDB); code.emit8(10); // acc *= 10
    code.emit8(0x83); code.emit8(0xEA); code.emit8('0');
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xD2);
    code.emit8(0x48); code.emit8(0x01); code.emit8(0xD3); // acc += digit
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0xE9); size_t jNumBack = code.offset(); code.emit32(0);
    code.patchRel32(jNumBack, numLoop);
    code.patchRel32(jNumD1, code.offset());
    code.patchRel32(jNumD2, code.offset());
    code.patchRel32(jNumD3, code.offset());
    // Consume optional .frac / e+-exp digits so objects with floats parse cleanly
    size_t numSkipFrac = code.offset();
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83); size_t jFracDone = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x01);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('.');
    code.emit8(0x0F); code.emit8(0x84); size_t jFracGo = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('e');
    code.emit8(0x0F); code.emit8(0x84); size_t jFracGo2 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('E');
    code.emit8(0x0F); code.emit8(0x85); size_t jFracDone2 = code.offset(); code.emit32(0);
    code.patchRel32(jFracGo, code.offset());
    code.patchRel32(jFracGo2, code.offset());
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    size_t fracLoop = code.offset();
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x49); code.emit8(0x3B); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83); size_t jFracEnd1 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x01);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('+');
    code.emit8(0x0F); code.emit8(0x84); size_t jFracEat1 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('-');
    code.emit8(0x0F); code.emit8(0x84); size_t jFracEat2 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('0');
    code.emit8(0x0F); code.emit8(0x82); size_t jFracEnd2 = code.offset(); code.emit32(0);
    code.emit8(0x80); code.emit8(0xFA); code.emit8('9');
    code.emit8(0x0F); code.emit8(0x87); size_t jFracEnd3 = code.offset(); code.emit32(0);
    code.patchRel32(jFracEat1, code.offset());
    code.patchRel32(jFracEat2, code.offset());
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0xE9); size_t jFracBack = code.offset(); code.emit32(0);
    code.patchRel32(jFracBack, fracLoop);
    code.patchRel32(jFracEnd1, code.offset());
    code.patchRel32(jFracEnd2, code.offset());
    code.patchRel32(jFracEnd3, code.offset());
    code.emit8(0xE9); size_t jFracAgain = code.offset(); code.emit32(0);
    code.patchRel32(jFracAgain, numSkipFrac);
    code.patchRel32(jFracDone, code.offset());
    code.patchRel32(jFracDone2, code.offset());
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xED);
    code.emit8(0x0F); code.emit8(0x84); size_t jNumPos = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xDB); // neg rbx
    code.patchRel32(jNumPos, code.offset());
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xD8); // rax = acc
    code.emit8(0xE9); size_t jJvRet7 = code.offset(); code.emit32(0);
    code.patchRel32(jJvZero, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jJvRet1, code.offset());
    code.patchRel32(jJvRet2, code.offset());
    code.patchRel32(jJvRet3, code.offset());
    code.patchRel32(jJvRet4, code.offset());
    code.patchRel32(jJvRet5, code.offset());
    code.patchRel32(jJvRet6, code.offset());
    code.patchRel32(jJvRet7, code.offset());
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x5D); code.emit8(0xC3);

    // Public entry: jsonParseString(rdi=StrObj*) -> rax=val
    stubs.jsonParseString = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    // Reset kJsonErrAddr = 0
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2050ULL);
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0x03); code.emit32(0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(24);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x07); // rax = ptr
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x04); code.emit8(0x24);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x47); code.emit8(8); // rax = len
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x44); code.emit8(0x24); code.emit8(16); code.emit32(0);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // empty string -> error
    code.emit8(0x0F); code.emit8(0x85); size_t jJpNonEmpty = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2050ULL);
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0x03); code.emit32(1);
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xE9); size_t jJpEmptyRet = code.offset(); code.emit32(0);
    code.patchRel32(jJpNonEmpty, code.offset());
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xE4); // r12 = cursor*
    code.emitRel32Call(jsonParseValOff);
    code.patchRel32(jJpEmptyRet, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(24);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // floatToStr(rdi=doubleBits) -> rax=StrObj* (compact fixed decimal)
    // Matches printFloat: nan, inf, -inf, sign-preserving -0.x, trimmed 1..6 frac digits
    // -------------------------------------------------------------------------
    stubs.floatToStr = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); // [rbp-8] = r12
    code.emit8(0x41); code.emit8(0x55); // [rbp-16] = r13
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(48); // frame down to [rbp-64]
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC7); // xmm0 = rdi
    // NaN check: ucomisd xmm0, xmm0; jp .nan
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x2E); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x8A); size_t jFtsNan = code.offset(); code.emit32(0);
    // Sign check via GPR bits
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xF8); // rax = rdi
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xED); // r13 = 0 (isNeg)
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
    code.emit8(0x0F); code.emit8(0x89); size_t jFtsPos = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x01); code.emit8(0xC0); // shl rax, 1
    code.emit8(0x48); code.emit8(0xD1); code.emit8(0xE8); // shr rax, 1 (clear sign bit)
    code.emit8(0x41); code.emit8(0xBD); code.emit32(1);   // r13 = 1
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC0); // movq xmm0, rax
    code.patchRel32(jFtsPos, code.offset());
    // Inf check
    code.emit8(0x48); code.emit8(0xB9); code.emit64(0x7FF0000000000000ULL);
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
    code.emit8(0x0F); code.emit8(0x84); size_t jFtsInf = code.offset(); code.emit32(0);
    // Save abs double and intPart
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x45); code.emit8(0xE8); // movsd [rbp-24], xmm0
    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2C); code.emit8(0xF8); // cvttsd2si rdi, xmm0
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x7D); code.emit8(0xE0); // mov [rbp-32], rdi
    code.emitRel32Call(stubs.intToStr);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = intStr
    // Prepend '-' if negative (preserves -0.x)
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xED); // test r13, r13
    code.emit8(0x0F); code.emit8(0x84); size_t jFtsNoNeg = code.offset(); code.emit32(0);
    emitHeapConstStr("-", 1);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = "-"
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE6); // rsi = r12
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = "-" + intStr
    code.patchRel32(jFtsNoNeg, code.offset());
    // frac = round((absVal - double(intPart)) * 1000000.0)
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x45); code.emit8(0xE8); // movsd xmm0, [rbp-24]
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7D); code.emit8(0xE0); // mov rdi, [rbp-32]
    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xCF); // cvtsi2sd xmm1, rdi
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0xC1); // subsd xmm0, xmm1
    code.emit8(0x48); code.emit8(0xB8); code.emit64(0x412E848000000000ULL); // 1000000.0
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC8);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC1); // mulsd xmm0, xmm1
    code.emit8(0x48); code.emit8(0xB8); code.emit64(0x3FE0000000000000ULL); // 0.5
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC8);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xC1); // addsd xmm0, xmm1
    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2C); code.emit8(0xC0); // cvttsd2si rax, xmm0
    // Clamp frac into [0, 999999]
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x89); size_t jFtsFracLo = code.offset(); code.emit32(0);
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jFtsFracLo, code.offset());
    code.emit8(0x48); code.emit8(0x3D); code.emit32(999999);
    code.emit8(0x0F); code.emit8(0x8E); size_t jFtsFracHi = code.offset(); code.emit32(0);
    code.emit8(0xB8); code.emit32(999999);
    code.patchRel32(jFtsFracHi, code.offset());
    // Format 6 digits into [rbp-47 .. rbp-42], '.' at [rbp-48]
    code.emit8(0xC6); code.emit8(0x45); code.emit8(0xD0); code.emit8('.');
    code.emit8(0xB9); code.emit32(10);
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x45); code.emit8(0xD6); // lea r8, [rbp-42]
    code.emit8(0x41); code.emit8(0xB9); code.emit32(6);
    size_t ftsLoop = code.offset();
    code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF1); // div rcx
    code.emit8(0x80); code.emit8(0xC2); code.emit8('0');
    code.emit8(0x41); code.emit8(0x88); code.emit8(0x10); // mov [r8], dl
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC8); // dec r8
    code.emit8(0x41); code.emit8(0xFF); code.emit8(0xC9); // dec r9d
    code.emit8(0x0F); code.emit8(0x85); size_t jFtsLoop = code.offset(); code.emit32(0);
    code.patchRel32(jFtsLoop, ftsLoop);
    // Trim trailing zeros, keeping at least 1 fractional digit (len in [2..7])
    code.emit8(0xBA); code.emit32(7);
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x45); code.emit8(0xD6); // lea r8, [rbp-42]
    size_t ftsTrim = code.offset();
    code.emit8(0x83); code.emit8(0xFA); code.emit8(2);
    code.emit8(0x0F); code.emit8(0x8E); size_t jFtsTrim1 = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x80); code.emit8(0x38); code.emit8('0');
    code.emit8(0x0F); code.emit8(0x85); size_t jFtsTrim2 = code.offset(); code.emit32(0);
    code.emit8(0xFF); code.emit8(0xCA);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC8);
    code.emit8(0xE9); size_t jFtsTrimBack = code.offset(); code.emit32(0);
    code.patchRel32(jFtsTrimBack, ftsTrim);
    code.patchRel32(jFtsTrim1, code.offset());
    code.patchRel32(jFtsTrim2, code.offset());
    // Allocate frac StrObj (32 bytes = 16 header + 16 payload)
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xD5); // r13 = len (2..7)
    code.emit8(0xBF); code.emit32(32);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x48); code.emit8(16); // rcx = rax+16
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x08); // [rax] = rcx
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x68); code.emit8(8);  // [rax+8] = r13
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x4D); code.emit8(0xD0); // rcx = [rbp-48]
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x48); code.emit8(16);   // [rax+16] = rcx
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7); // rdi = r12
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = rax
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0xE9); size_t jFtsDone1 = code.offset(); code.emit32(0);
    // .nan
    code.patchRel32(jFtsNan, code.offset());
    emitHeapConstStr("nan", 3);
    code.emit8(0xE9); size_t jFtsDone2 = code.offset(); code.emit32(0);
    // .inf
    code.patchRel32(jFtsInf, code.offset());
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xED); // test r13, r13
    code.emit8(0x0F); code.emit8(0x85); size_t jFtsNegInf = code.offset(); code.emit32(0);
    emitHeapConstStr("inf", 3);
    code.emit8(0xE9); size_t jFtsDone3 = code.offset(); code.emit32(0);
    code.patchRel32(jFtsNegInf, code.offset());
    emitHeapConstStr("-inf", 4);
    code.patchRel32(jFtsDone1, code.offset());
    code.patchRel32(jFtsDone2, code.offset());
    code.patchRel32(jFtsDone3, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(48);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // jsonArrStringify(rdi=ArrObj*) -> rax=StrObj* ("[a,b,...]")
    // -------------------------------------------------------------------------
    stubs.jsonArrStringify = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = arr
    emitHeapConstStr("[", 1);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = out
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xF6); // r14 = i = 0
    size_t jaL = code.offset();
    code.emit8(0x4D); code.emit8(0x3B); code.emit8(0x34); code.emit8(0x24); // cmp r14, arr.len
    code.emit8(0x0F); code.emit8(0x83); size_t jJaDone = code.offset(); code.emit32(0);
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x84); size_t jJaNoC = code.offset(); code.emit32(0);
    emitHeapConstStr(", ", 2);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    code.patchRel32(jJaNoC, code.offset());
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x4A); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0xF0); // rdi = data[r14]
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x74); code.emit8(0x24); code.emit8(8); // rsi = rawCap
    code.emit8(0x48); code.emit8(0xC1); code.emit8(0xEE); code.emit8(56);   // rsi = elemKindEnc (0, vk+1, or 0xFE)
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x84); size_t jJaDefInt = code.offset(); code.emit32(0);
    // 0xFE = heterogeneous array with per-element kind byte at data + cap*8 + i
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xFE); code.emit32(0xFE);
    code.emit8(0x0F); code.emit8(0x85); size_t jJaHomo = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(8); // rcx = rawCap
    code.emit8(0x48); code.emit8(0xBA); code.emit64(0x00FFFFFFFFFFFFFFull);
    code.emit8(0x48); code.emit8(0x21); code.emit8(0xD1);                   // rcx = cap
    code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE1); code.emit8(3);    // rcx = cap * 8
    code.emit8(0x49); code.emit8(0x03); code.emit8(0x4C); code.emit8(0x24); code.emit8(16); // rcx = data + cap*8
    code.emit8(0x4C); code.emit8(0x01); code.emit8(0xF1);                   // rcx += r14
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x31);                   // movzx esi, byte [rcx]
    code.emit8(0xE9); size_t jJaCallHet = code.offset(); code.emit32(0);
    code.patchRel32(jJaHomo, code.offset());
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xCE);                   // rsi = vk
    code.patchRel32(jJaCallHet, code.offset());
    code.emit8(0xE8); size_t jJaCallJson = code.offset(); code.emit32(0);   // call jsonStringify
    code.emit8(0xE9); size_t jJaValDone = code.offset(); code.emit32(0);
    code.patchRel32(jJaDefInt, code.offset());
    code.emitRel32Call(stubs.intToStr);
    code.patchRel32(jJaValDone, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6);
    code.emit8(0xE9); size_t jJaB = code.offset(); code.emit32(0);
    code.patchRel32(jJaB, jaL);
    code.patchRel32(jJaDone, code.offset());
    emitHeapConstStr("]", 1);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // jsonMapStringify(rdi=MapObj*) -> rax=StrObj* ({"k":v,...})
    // -------------------------------------------------------------------------
    stubs.jsonMapStringify = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = map
    emitHeapConstStr("{", 1);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = out
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xF6); // r14 = i = 0
    size_t jmL = code.offset();
    code.emit8(0x4D); code.emit8(0x3B); code.emit8(0x34); code.emit8(0x24); // cmp r14, map.len
    code.emit8(0x0F); code.emit8(0x83); size_t jJmDone = code.offset(); code.emit32(0);
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x84); size_t jJmNoC = code.offset(); code.emit32(0);
    emitHeapConstStr(", ", 2);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    code.patchRel32(jJmNoC, code.offset());
    // out += "\""
    emitHeapConstStr("\"", 1);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    // entry = map->entries + r14 * 24 -> r15
    code.emit8(0x4D); code.emit8(0x6B); code.emit8(0xFE); code.emit8(24);
    code.emit8(0x4D); code.emit8(0x03); code.emit8(0x7C); code.emit8(0x24); code.emit8(16);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x3F); // key
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x47); code.emit8(16); // isStrKey (bit 0)
    code.emit8(0x48); code.emit8(0xA9); code.emit32(1);                   // test rax, 1
    code.emit8(0x0F); code.emit8(0x85); size_t jJmStrK = code.offset(); code.emit32(0);
    code.emitRel32Call(stubs.intToStr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0xE9); size_t jJmKeyCat = code.offset(); code.emit32(0);
    code.patchRel32(jJmStrK, code.offset());
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xFE);
    code.patchRel32(jJmKeyCat, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    // out += "\": "
    emitHeapConstStr("\": ", 3);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    // val = entry->val; vkEnc = (entry->isStrKey >> 8) & 0xFF
    code.emit8(0x4D); code.emit8(0x6B); code.emit8(0xFE); code.emit8(24);
    code.emit8(0x4D); code.emit8(0x03); code.emit8(0x7C); code.emit8(0x24); code.emit8(16);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x7F); code.emit8(8);  // rdi = val
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x77); code.emit8(16); // rsi = isStrKey | ((vk+1)<<8)
    code.emit8(0x48); code.emit8(0xC1); code.emit8(0xEE); code.emit8(8);  // shr rsi, 8
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xE6); code.emit32(0xFFu);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x84); size_t jJmDefInt = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xCE);                 // rsi = vk
    code.emit8(0xE8); size_t jJmCallJson = code.offset(); code.emit32(0); // call jsonStringify
    code.emit8(0xE9); size_t jJmValDone = code.offset(); code.emit32(0);
    code.patchRel32(jJmDefInt, code.offset());
    code.emitRel32Call(stubs.intToStr);
    code.patchRel32(jJmValDone, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6);
    code.emit8(0xE9); size_t jJmB = code.offset(); code.emit32(0);
    code.patchRel32(jJmB, jmL);
    code.patchRel32(jJmDone, code.offset());
    emitHeapConstStr("}", 1);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // jsonStringify(rdi=val, rsi=kind) -> rax=StrObj*
    // Handles INT(0), FLOAT(1), BOOL(2), STRING(3), ARRAY(4), MAP(5)
    // -------------------------------------------------------------------------
    stubs.jsonStringify = code.offset();
    code.patchRel32(jJaCallJson, stubs.jsonStringify);
    code.patchRel32(jJmCallJson, stubs.jsonStringify);
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    // BOOL(2)
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xFE); code.emit8(2);
    code.emit8(0x0F); code.emit8(0x85); size_t jJsNotBool = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x84); size_t jJsFalse = code.offset(); code.emit32(0);
    emitHeapConstStr("true", 4);
    code.emit8(0xE9); size_t jJsRetB1 = code.offset(); code.emit32(0);
    code.patchRel32(jJsFalse, code.offset());
    emitHeapConstStr("false", 5);
    code.emit8(0xE9); size_t jJsRetB2 = code.offset(); code.emit32(0);
    code.patchRel32(jJsNotBool, code.offset());
    // STRING(3): escape '\' -> '\\' and '"' -> '\"', then wrap in quotes
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xFE); code.emit8(3);
    code.emit8(0x0F); code.emit8(0x85); size_t jJsNotStr = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = raw str
    emitHeapConstStr("\\", 1);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = "\\"
    emitHeapConstStr("\\\\", 2);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = "\\\\"
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7); // rdi = r12
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE); // rsi = r13
    code.emitRel32Call(stubs.strReplace);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = escaped bs
    emitHeapConstStr("\"", 1);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = "\""
    emitHeapConstStr("\\\"", 2);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = "\\\""
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7); // rdi = r12
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE); // rsi = r13
    code.emitRel32Call(stubs.strReplace);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = escaped quotes
    // Escape '\n' -> "\\n"
    emitHeapConstStr("\n", 1);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    emitHeapConstStr("\\n", 2);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE);
    code.emitRel32Call(stubs.strReplace);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4);
    // Escape '\r' -> "\\r"
    emitHeapConstStr("\r", 1);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    emitHeapConstStr("\\r", 2);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE);
    code.emitRel32Call(stubs.strReplace);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4);
    // Escape '\t' -> "\\t"
    emitHeapConstStr("\t", 1);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    emitHeapConstStr("\\t", 2);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE);
    code.emitRel32Call(stubs.strReplace);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4);
    emitHeapConstStr("\"", 1);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4);
    emitHeapConstStr("\"", 1);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0xE9); size_t jJsRet1 = code.offset(); code.emit32(0);
    code.patchRel32(jJsNotStr, code.offset());
    // FLOAT(1)
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xFE); code.emit8(1);
    code.emit8(0x0F); code.emit8(0x85); size_t jJsNotFlt = code.offset(); code.emit32(0);
    code.emitRel32Call(stubs.floatToStr);
    code.emit8(0xE9); size_t jJsRetF = code.offset(); code.emit32(0);
    code.patchRel32(jJsNotFlt, code.offset());
    // ARRAY(4)
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xFE); code.emit8(4);
    code.emit8(0x0F); code.emit8(0x85); size_t jJsNotArr = code.offset(); code.emit32(0);
    code.emitRel32Call(stubs.jsonArrStringify);
    code.emit8(0xE9); size_t jJsRetA = code.offset(); code.emit32(0);
    code.patchRel32(jJsNotArr, code.offset());
    // MAP(5)
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xFE); code.emit8(5);
    code.emit8(0x0F); code.emit8(0x85); size_t jJsNotMap = code.offset(); code.emit32(0);
    code.emitRel32Call(stubs.jsonMapStringify);
    code.emit8(0xE9); size_t jJsRet2 = code.offset(); code.emit32(0);
    code.patchRel32(jJsNotMap, code.offset());
    // default: INT(0)
    code.emitRel32Call(stubs.intToStr);
    code.patchRel32(jJsRetB1, code.offset());
    code.patchRel32(jJsRetB2, code.offset());
    code.patchRel32(jJsRet1, code.offset());
    code.patchRel32(jJsRetF, code.offset());
    code.patchRel32(jJsRetA, code.offset());
    code.patchRel32(jJsRet2, code.offset());
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // jsonCompact(rdi=StrObj*) -> rax=StrObj* (strips WS outside JSON strings)
    // -------------------------------------------------------------------------
    stubs.jsonCompact = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x53);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = in StrObj*
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x5C); code.emit8(0x24); code.emit8(8); // rbx = in.len
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x7B); code.emit8(17); // rdi = len + 17
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = out StrObj*
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x48); code.emit8(16); // rcx = out.data
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x08); // out->ptr = out.data
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24); // rsi = in->ptr
    code.emit8(0x31); code.emit8(0xD2); // rdx = i = 0
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xF6); // r14 = outLen = 0
    code.emit8(0x31); code.emit8(0xC0); // eax = (inStr << 8) | escaped
    size_t jcLoop = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xDA); // cmp rdx, rbx
    code.emit8(0x0F); code.emit8(0x83); size_t jJcDone = code.offset(); code.emit32(0);
    code.emit8(0x44); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x3C); code.emit8(0x16); // movzx r15d, byte [rsi+rdx]
    // if (inStr) (ah != 0)
    code.emit8(0x84); code.emit8(0xE4);
    code.emit8(0x0F); code.emit8(0x84); size_t jJcOutStr = code.offset(); code.emit32(0);
    // Inside string: if (escaped) clear escaped and emit
    code.emit8(0x84); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x84); size_t jJcNotEsc = code.offset(); code.emit32(0);
    code.emit8(0x30); code.emit8(0xC0); // al = 0
    code.emit8(0xE9); size_t jJcEmit1 = code.offset(); code.emit32(0);
    code.patchRel32(jJcNotEsc, code.offset());
    // if (ch == '\\') al = 1
    code.emit8(0x41); code.emit8(0x80); code.emit8(0xFF); code.emit8('\\');
    code.emit8(0x0F); code.emit8(0x85); size_t jJcNotBs = code.offset(); code.emit32(0);
    code.emit8(0xB0); code.emit8(0x01); // al = 1
    code.emit8(0xE9); size_t jJcEmit2 = code.offset(); code.emit32(0);
    code.patchRel32(jJcNotBs, code.offset());
    // if (ch == '"') ah = 0
    code.emit8(0x41); code.emit8(0x80); code.emit8(0xFF); code.emit8('"');
    code.emit8(0x0F); code.emit8(0x85); size_t jJcEmit3 = code.offset(); code.emit32(0);
    code.emit8(0x30); code.emit8(0xE4); // ah = 0
    code.emit8(0xE9); size_t jJcEmit4 = code.offset(); code.emit32(0);
    // Outside string
    code.patchRel32(jJcOutStr, code.offset());
    code.emit8(0x41); code.emit8(0x80); code.emit8(0xFF); code.emit8('"');
    code.emit8(0x0F); code.emit8(0x85); size_t jJcCheckWs = code.offset(); code.emit32(0);
    code.emit8(0xB4); code.emit8(0x01); // ah = 1
    code.emit8(0xE9); size_t jJcEmit5 = code.offset(); code.emit32(0);
    code.patchRel32(jJcCheckWs, code.offset());
    code.emit8(0x41); code.emit8(0x80); code.emit8(0xFF); code.emit8(' ');
    code.emit8(0x0F); code.emit8(0x84); size_t jJcSkip1 = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x80); code.emit8(0xFF); code.emit8('\t');
    code.emit8(0x0F); code.emit8(0x84); size_t jJcSkip2 = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x80); code.emit8(0xFF); code.emit8('\n');
    code.emit8(0x0F); code.emit8(0x84); size_t jJcSkip3 = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x80); code.emit8(0xFF); code.emit8('\r');
    code.emit8(0x0F); code.emit8(0x84); size_t jJcSkip4 = code.offset(); code.emit32(0);
    // emit byte
    size_t jcEmitPos = code.offset();
    code.patchRel32(jJcEmit1, jcEmitPos);
    code.patchRel32(jJcEmit2, jcEmitPos);
    code.patchRel32(jJcEmit3, jcEmitPos);
    code.patchRel32(jJcEmit4, jcEmitPos);
    code.patchRel32(jJcEmit5, jcEmitPos);
    code.emit8(0x46); code.emit8(0x88); code.emit8(0x3C); code.emit8(0x31); // mov byte [rcx+r14], r15b
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6); // inc r14
    size_t jcNextPos = code.offset();
    code.patchRel32(jJcSkip1, jcNextPos);
    code.patchRel32(jJcSkip2, jcNextPos);
    code.patchRel32(jJcSkip3, jcNextPos);
    code.patchRel32(jJcSkip4, jcNextPos);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC2); // inc rdx
    code.emit8(0xE9); size_t jJcBack = code.offset(); code.emit32(0);
    code.patchRel32(jJcBack, jcLoop);
    code.patchRel32(jJcDone, code.offset());
    code.emit8(0x42); code.emit8(0xC6); code.emit8(0x04); code.emit8(0x31); code.emit8(0x00); // NUL terminate
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x75); code.emit8(8); // out->len = r14
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8); // rax = out
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D);
    code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // cryptoSha256Hex(rdi=StrObj*) -> rax=StrObj* (64 lowercase hex chars)
    // Pure FIPS 180-4 SHA-256 in freestanding x86-64.
    // -------------------------------------------------------------------------
    static constexpr uint32_t kSha256[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    stubs.cryptoSha256Hex = code.offset();
    // push rbp; mov rbp, rsp; push r12-r15; push rbx; sub rsp, 600
    // Layout on stack [rsp + ...]:
    //   [0..255]   W[64] (uint32_t)
    //   [256..511] K[64] (uint32_t)
    //   [512..543] H[8]  (uint32_t)
    //   [544..575] a..h  (uint32_t)
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(600);
    // r12 = inPtr, r13 = inLen
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x27);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x6F); code.emit8(8);
    // Init K[0..63] at [rsp+256..]
    for (int i = 0; i < 64; ++i) {
        code.emit8(0xC7); code.emit8(0x84); code.emit8(0x24);
        code.emit32(static_cast<uint32_t>(256 + i * 4));
        code.emit32(kSha256[i]);
    }
    // Init H[0..7] at [rsp+512..]
    static constexpr uint32_t kH0[8] = {
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u
    };
    for (int i = 0; i < 8; ++i) {
        code.emit8(0xC7); code.emit8(0x84); code.emit8(0x24);
        code.emit32(static_cast<uint32_t>(512 + i * 4));
        code.emit32(kH0[i]);
    }
    // paddedLen = ((inLen + 9 + 63) / 64) * 64 = (inLen + 72) & ~63
    code.emit8(0x4D); code.emit8(0x8D); code.emit8(0x75); code.emit8(72); // r14 = inLen + 72
    code.emit8(0x49); code.emit8(0x83); code.emit8(0xE6); code.emit8(0xC0); // r14 &= ~63
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);
    code.emitRel32Call(stubs.allocBytes);                                 // rax = padded (zeroed by mmap? ensure zero tail)
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7);                 // r15 = padded
    // zero padded[0..r14-1]
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF1);
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xF3); code.emit8(0xAA);
    // copy inPtr[0..inLen-1] into padded
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE9);
    code.emit8(0xF3); code.emit8(0xA4);
    // padded[inLen] = 0x80
    code.emit8(0x43); code.emit8(0xC6); code.emit8(0x04); code.emit8(0x2F); code.emit8(0x80);
    // bitLen = inLen * 8 -> big-endian at padded[r14 - 8]
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x45); code.emit8(0);
    code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE0); code.emit8(3);
    code.emit8(0x48); code.emit8(0x0F); code.emit8(0xC8); // bswap rax
    code.emit8(0x4B); code.emit8(0x89); code.emit8(0x44); code.emit8(0x37); code.emit8(0xF8); // [r15+r14-8] = rax

    // Block loop: rbx = off = 0; while off < r14
    code.emit8(0x31); code.emit8(0xDB);
    size_t shaBlk = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xF3);
    code.emit8(0x0F); code.emit8(0x83); size_t jShaDone = code.offset(); code.emit32(0);
    // Load W[0..15] big-endian from r15+rbx
    code.emit8(0x31); code.emit8(0xC9);
    size_t shaW0 = code.offset();
    code.emit8(0x83); code.emit8(0xF9); code.emit8(16);
    code.emit8(0x0F); code.emit8(0x83); size_t jShaW0Done = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x34); code.emit8(0x1F); // rsi = r15 + rbx
    code.emit8(0x8B); code.emit8(0x04); code.emit8(0x8E);                   // eax = [rsi+rcx*4]
    code.emit8(0x0F); code.emit8(0xC8);                   // bswap eax
    code.emit8(0x89); code.emit8(0x04); code.emit8(0x8C); // W[rcx] = eax
    code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jShaW0B = code.offset(); code.emit32(0);
    code.patchRel32(jShaW0B, shaW0);
    code.patchRel32(jShaW0Done, code.offset());
    // Expand W[16..63]
    code.emit8(0xB9); code.emit32(16);
    size_t shaW1 = code.offset();
    code.emit8(0x83); code.emit8(0xF9); code.emit8(64);
    code.emit8(0x0F); code.emit8(0x83); size_t jShaW1Done = code.offset(); code.emit32(0);
    // s0 = ror(W[i-15],7) ^ ror(W[i-15],18) ^ (W[i-15]>>3)
    code.emit8(0x8B); code.emit8(0x44); code.emit8(0x8C); code.emit8(0xC4); // [rsp+rcx*4-60]
    code.emit8(0x89); code.emit8(0xC2); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0xC1); code.emit8(0xC8); code.emit8(7);
    code.emit8(0xC1); code.emit8(0xCA); code.emit8(18);
    code.emit8(0xC1); code.emit8(0xEE); code.emit8(3);
    code.emit8(0x31); code.emit8(0xD0); code.emit8(0x31); code.emit8(0xF0); // eax = s0
    code.emit8(0x89); code.emit8(0xC7);                                     // edi = s0
    // s1 = ror(W[i-2],17) ^ ror(W[i-2],19) ^ (W[i-2]>>10)
    code.emit8(0x8B); code.emit8(0x44); code.emit8(0x8C); code.emit8(0xF8); // [rsp+rcx*4-8]
    code.emit8(0x89); code.emit8(0xC2); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0xC1); code.emit8(0xC8); code.emit8(17);
    code.emit8(0xC1); code.emit8(0xCA); code.emit8(19);
    code.emit8(0xC1); code.emit8(0xEE); code.emit8(10);
    code.emit8(0x31); code.emit8(0xD0); code.emit8(0x31); code.emit8(0xF0); // eax = s1
    code.emit8(0x01); code.emit8(0xF8);                                     // eax = s0 + s1
    code.emit8(0x03); code.emit8(0x44); code.emit8(0x8C); code.emit8(0xC0); // + W[i-16] (-64)
    code.emit8(0x03); code.emit8(0x44); code.emit8(0x8C); code.emit8(0xE4); // + W[i-7] (-28)
    code.emit8(0x89); code.emit8(0x04); code.emit8(0x8C);                   // W[i] = eax
    code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jShaW1B = code.offset(); code.emit32(0);
    code.patchRel32(jShaW1B, shaW1);
    code.patchRel32(jShaW1Done, code.offset());
    // Copy H[0..7] -> a..h at [rsp+544..575]
    for (int i = 0; i < 8; ++i) {
        code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24); code.emit32(static_cast<uint32_t>(512 + i * 4));
        code.emit8(0x89); code.emit8(0x84); code.emit8(0x24); code.emit32(static_cast<uint32_t>(544 + i * 4));
    }
    // 64 compression rounds
    code.emit8(0x31); code.emit8(0xC9);
    size_t shaR = code.offset();
    code.emit8(0x83); code.emit8(0xF9); code.emit8(64);
    code.emit8(0x0F); code.emit8(0x83); size_t jShaRDone = code.offset(); code.emit32(0);
    // S1 = ror(e,6)^ror(e,11)^ror(e,25)  (e = [rsp+560])
    code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24); code.emit32(560); // e
    code.emit8(0x89); code.emit8(0xC2); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0xC1); code.emit8(0xC8); code.emit8(6);
    code.emit8(0xC1); code.emit8(0xCA); code.emit8(11);
    code.emit8(0xC1); code.emit8(0xCE); code.emit8(25);
    code.emit8(0x31); code.emit8(0xD0); code.emit8(0x31); code.emit8(0xF0);
    code.emit8(0x89); code.emit8(0xC7); // edi = S1
    // ch = (e & f) ^ (~e & g)
    code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24); code.emit32(560); // e
    code.emit8(0x89); code.emit8(0xC2);
    code.emit8(0x23); code.emit8(0x84); code.emit8(0x24); code.emit32(564); // e & f
    code.emit8(0xF7); code.emit8(0xD2);                                     // ~e
    code.emit8(0x23); code.emit8(0x94); code.emit8(0x24); code.emit32(568); // ~e & g
    code.emit8(0x31); code.emit8(0xD0);                                     // eax = ch
    // temp1 = h + S1 + ch + K[i] + W[i] -> r8d
    code.emit8(0x01); code.emit8(0xF8);
    code.emit8(0x03); code.emit8(0x84); code.emit8(0x24); code.emit32(572); // + h
    code.emit8(0x03); code.emit8(0x84); code.emit8(0x8C); code.emit32(256); // + K[i]
    code.emit8(0x03); code.emit8(0x04); code.emit8(0x8C);                   // + W[i]
    code.emit8(0x41); code.emit8(0x89); code.emit8(0xC0);                   // r8d = temp1
    // S0 = ror(a,2)^ror(a,13)^ror(a,22)
    code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24); code.emit32(544); // a
    code.emit8(0x89); code.emit8(0xC2); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0xC1); code.emit8(0xC8); code.emit8(2);
    code.emit8(0xC1); code.emit8(0xCA); code.emit8(13);
    code.emit8(0xC1); code.emit8(0xCE); code.emit8(22);
    code.emit8(0x31); code.emit8(0xD0); code.emit8(0x31); code.emit8(0xF0);
    code.emit8(0x89); code.emit8(0xC7); // edi = S0
    // maj = (a & b) ^ (a & c) ^ (b & c)
    code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24); code.emit32(544); // a
    code.emit8(0x8B); code.emit8(0x94); code.emit8(0x24); code.emit32(548); // b
    code.emit8(0x8B); code.emit8(0xB4); code.emit8(0x24); code.emit32(552); // c
    code.emit8(0x41); code.emit8(0x89); code.emit8(0xC1); // r9d = a
    code.emit8(0x41); code.emit8(0x21); code.emit8(0xD1); // r9d = a&b
    code.emit8(0x41); code.emit8(0x89); code.emit8(0xC2); // r10d = a
    code.emit8(0x41); code.emit8(0x21); code.emit8(0xF2); // r10d = a&c
    code.emit8(0x21); code.emit8(0xF2);                   // edx = b&c
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xD1); // r9d ^= r10d
    code.emit8(0x41); code.emit8(0x31); code.emit8(0xD1); // r9d ^= edx (maj)
    code.emit8(0x44); code.emit8(0x01); code.emit8(0xCF); // edi = S0 + maj (temp2)
    // Shift working vars: h=g, g=f, f=e, e=d+temp1, d=c, c=b, b=a, a=temp1+temp2
    for (int i = 6; i >= 4; --i) {
        code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24); code.emit32(static_cast<uint32_t>(544 + i * 4));
        code.emit8(0x89); code.emit8(0x84); code.emit8(0x24); code.emit32(static_cast<uint32_t>(544 + (i + 1) * 4));
    }
    code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24); code.emit32(556); // d
    code.emit8(0x44); code.emit8(0x01); code.emit8(0xC0);                   // d + temp1
    code.emit8(0x89); code.emit8(0x84); code.emit8(0x24); code.emit32(560); // e = d + temp1
    for (int i = 2; i >= 0; --i) {
        code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24); code.emit32(static_cast<uint32_t>(544 + i * 4));
        code.emit8(0x89); code.emit8(0x84); code.emit8(0x24); code.emit32(static_cast<uint32_t>(544 + (i + 1) * 4));
    }
    // r8d = temp1 + temp2 (edi)
    code.emit8(0x41); code.emit8(0x01); code.emit8(0xF8);
    code.emit8(0x44); code.emit8(0x89); code.emit8(0x84); code.emit8(0x24); code.emit32(544);
    code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jShaRB = code.offset(); code.emit32(0);
    code.patchRel32(jShaRB, shaR);
    code.patchRel32(jShaRDone, code.offset());
    // H[i] += a..h
    for (int i = 0; i < 8; ++i) {
        code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24); code.emit32(static_cast<uint32_t>(544 + i * 4));
        code.emit8(0x01); code.emit8(0x84); code.emit8(0x24); code.emit32(static_cast<uint32_t>(512 + i * 4));
    }
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC3); code.emit8(64);
    code.emit8(0xE9); size_t jShaBlkB = code.offset(); code.emit32(0);
    code.patchRel32(jShaBlkB, shaBlk);
    code.patchRel32(jShaDone, code.offset());
    // Allocate 64-byte hex string StrObj* (16 header + 64 data = 80 bytes)
    code.emit8(0xBF); code.emit32(80);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x50); code.emit8(16);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x10);
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x40); code.emit8(8); code.emit32(64);
    // Format H[0..7] as 64 lowercase hex chars at [rdx + ...]
    code.emit8(0x31); code.emit8(0xC9);
    size_t shaHexL = code.offset();
    code.emit8(0x83); code.emit8(0xF9); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83); size_t jShaHexD = code.offset(); code.emit32(0);
    code.emit8(0x8B); code.emit8(0xB4); code.emit8(0x8C); code.emit32(512); // esi = H[i]
    code.emit8(0x31); code.emit8(0xFF);
    size_t shaNib = code.offset();
    code.emit8(0x83); code.emit8(0xFF); code.emit8(8);
    code.emit8(0x0F); code.emit8(0x83); size_t jShaNibD = code.offset(); code.emit32(0);
    code.emit8(0xC1); code.emit8(0xC6); code.emit8(4); // rol esi, 4 (MS nibble first)
    code.emit8(0x41); code.emit8(0x89); code.emit8(0xF0);
    code.emit8(0x41); code.emit8(0x83); code.emit8(0xE0); code.emit8(0x0F);
    code.emit8(0x41); code.emit8(0x80); code.emit8(0xF8); code.emit8(10);
    code.emit8(0x0F); code.emit8(0x83); size_t jNibA = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x80); code.emit8(0xC0); code.emit8('0');
    code.emit8(0xE9); size_t jNibS = code.offset(); code.emit32(0);
    code.patchRel32(jNibA, code.offset());
    code.emit8(0x41); code.emit8(0x80); code.emit8(0xC0); code.emit8('a' - 10);
    code.patchRel32(jNibS, code.offset());
    code.emit8(0x44); code.emit8(0x88); code.emit8(0x04); code.emit8(0x3A); // [rdx+rdi] = r8b
    code.emit8(0xFF); code.emit8(0xC7);
    code.emit8(0xE9); size_t jNibB = code.offset(); code.emit32(0);
    code.patchRel32(jNibB, shaNib);
    code.patchRel32(jShaNibD, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC2); code.emit8(8);
    code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jHexB = code.offset(); code.emit32(0);
    code.patchRel32(jHexB, shaHexL);
    code.patchRel32(jShaHexD, code.offset());
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(600);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // Freestanding AI tensor SSE2 kernels (ArrObj* of IEEE-754 double bits)
    // -------------------------------------------------------------------------
    // aiFill(rdi=count, rsi=doubleBits) -> rax=ArrObj*
    stubs.aiFill = code.offset();
    code.emit8(0x53); code.emit8(0x48); code.emit8(0x89); code.emit8(0xF3); // rbx = bits
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x08); // rcx = len
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16); // rdx = dataPtr
    code.emit8(0x31); code.emit8(0xF6);
    size_t aiFL = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xCE);
    code.emit8(0x0F); code.emit8(0x83); size_t jAiFD = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x1C); code.emit8(0xF2); // [rdx+rsi*8] = rbx
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6);
    code.emit8(0xE9); size_t jAiFB = code.offset(); code.emit32(0);
    code.patchRel32(jAiFB, aiFL);
    code.patchRel32(jAiFD, code.offset());
    code.emit8(0x5B); code.emit8(0xC3);

    // aiAdd(rdi=a, rsi=b) in-place a[i] += b[i]
    stubs.aiAdd = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F);                   // rcx = a.len
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x0E);                   // cmp rcx, b.len
    code.emit8(0x0F); code.emit8(0x86); size_t jAiALen = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0E);                   // rcx = b.len
    code.patchRel32(jAiALen, code.offset());
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(16);   // rdx = a.data
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x46); code.emit8(16);   // r8  = b.data
    code.emit8(0x31); code.emit8(0xC0);
    size_t aiAL = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
    code.emit8(0x0F); code.emit8(0x83); size_t jAiAD = code.offset(); code.emit32(0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0xC2);
    code.emit8(0xF2); code.emit8(0x41); code.emit8(0x0F); code.emit8(0x58); code.emit8(0x04); code.emit8(0xC0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x04); code.emit8(0xC2);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    code.emit8(0xE9); size_t jAiAB = code.offset(); code.emit32(0);
    code.patchRel32(jAiAB, aiAL);
    code.patchRel32(jAiAD, code.offset());
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xF8); code.emit8(0xC3);

    // aiSub(rdi=a, rsi=b) in-place a[i] -= b[i]
    stubs.aiSub = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F);
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x0E);
    code.emit8(0x0F); code.emit8(0x86); size_t jAiSLen = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0E);
    code.patchRel32(jAiSLen, code.offset());
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(16);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x46); code.emit8(16);
    code.emit8(0x31); code.emit8(0xC0);
    size_t aiSL = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
    code.emit8(0x0F); code.emit8(0x83); size_t jAiSD = code.offset(); code.emit32(0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0xC2);
    code.emit8(0xF2); code.emit8(0x41); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0x04); code.emit8(0xC0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x04); code.emit8(0xC2);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    code.emit8(0xE9); size_t jAiSB = code.offset(); code.emit32(0);
    code.patchRel32(jAiSB, aiSL);
    code.patchRel32(jAiSD, code.offset());
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xF8); code.emit8(0xC3);

    // aiScale(rdi=a, rsi=doubleBits) in-place a[i] *= s
    stubs.aiScale = code.offset();
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xCE); // xmm1 = rsi
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(16);
    code.emit8(0x31); code.emit8(0xC0);
    size_t aiScL = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
    code.emit8(0x0F); code.emit8(0x83); size_t jAiScD = code.offset(); code.emit32(0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0xC2);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC1);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x04); code.emit8(0xC2);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    code.emit8(0xE9); size_t jAiScB = code.offset(); code.emit32(0);
    code.patchRel32(jAiScB, aiScL);
    code.patchRel32(jAiScD, code.offset());
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xF8); code.emit8(0xC3);

    // aiMean(rdi=a) -> rax=doubleBits
    stubs.aiMean = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F); // rcx = len
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x84); size_t jAiMZ = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(16);
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0); // xmm0 = 0
    code.emit8(0x31); code.emit8(0xC0);
    size_t aiML = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
    code.emit8(0x0F); code.emit8(0x83); size_t jAiMD = code.offset(); code.emit32(0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0x04); code.emit8(0xC2);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    code.emit8(0xE9); size_t jAiMB = code.offset(); code.emit32(0);
    code.patchRel32(jAiMB, aiML);
    code.patchRel32(jAiMD, code.offset());
    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC9); // xmm1 = (double)rcx
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xC1); // xmm0 /= xmm1
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x7E); code.emit8(0xC0); // rax = xmm0
    code.emit8(0xC3);
    code.patchRel32(jAiMZ, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    // aiRelu(rdi=a, rsi=alphaBits) -> rax=ArrObj* (new array)
    stubs.aiRelu = code.offset();
    code.emit8(0x53); code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = a
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = alphaBits
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3F); // rdi = a.len
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC3); // rbx = out
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xD2); // xmm2 = 0
    code.emit8(0x66); code.emit8(0x49); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xCD); // xmm1 = alpha
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24); // rcx = len
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x74); code.emit8(0x24); code.emit8(16); // rsi = inData
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x53); code.emit8(16); // rdx = outData
    code.emit8(0x31); code.emit8(0xC0);
    size_t aiRL = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
    code.emit8(0x0F); code.emit8(0x83); size_t jAiRD = code.offset(); code.emit32(0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0xC6); // xmm0 = in[i]
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x2E); code.emit8(0xC2); // ucomisd xmm0, 0
    code.emit8(0x0F); code.emit8(0x83); size_t jAiRPos = code.offset(); code.emit32(0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC1); // xmm0 *= alpha
    code.patchRel32(jAiRPos, code.offset());
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x04); code.emit8(0xC2);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    code.emit8(0xE9); size_t jAiRB = code.offset(); code.emit32(0);
    code.patchRel32(jAiRB, aiRL);
    code.patchRel32(jAiRD, code.offset());
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xD8);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C); code.emit8(0x5B); code.emit8(0xC3);

    // aiMse(rdi=pred, rsi=target) -> rax=doubleBits
    stubs.aiMse = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x84); size_t jMseZ = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(16);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x46); code.emit8(16);
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0); // sum = 0
    code.emit8(0x31); code.emit8(0xC0);
    size_t mseL = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
    code.emit8(0x0F); code.emit8(0x83); size_t jMseD = code.offset(); code.emit32(0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x0C); code.emit8(0xC2); // xmm1 = pred[i]
    code.emit8(0xF2); code.emit8(0x41); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0x0C); code.emit8(0xC0); // - target[i]
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC9); // d*d
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xC1); // sum += d*d
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    code.emit8(0xE9); size_t jMseB = code.offset(); code.emit32(0);
    code.patchRel32(jMseB, mseL);
    code.patchRel32(jMseD, code.offset());
    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC9);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xC1);
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x7E); code.emit8(0xC0);
    code.emit8(0xC3);
    code.patchRel32(jMseZ, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    // aiL1(rdi=pred, rsi=target) -> rax=doubleBits
    stubs.aiL1 = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x84); size_t jL1Z = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(16);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x46); code.emit8(16);
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0);
    code.emit8(0x49); code.emit8(0xB9); code.emit64(0x7FFFFFFFFFFFFFFFULL);
    code.emit8(0x66); code.emit8(0x49); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xD1); // xmm2 = abs mask
    code.emit8(0x31); code.emit8(0xC0);
    size_t l1L = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
    code.emit8(0x0F); code.emit8(0x83); size_t jL1D = code.offset(); code.emit32(0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x0C); code.emit8(0xC2);
    code.emit8(0xF2); code.emit8(0x41); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0x0C); code.emit8(0xC0);
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x54); code.emit8(0xCA); // fabs
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xC1);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    code.emit8(0xE9); size_t jL1B = code.offset(); code.emit32(0);
    code.patchRel32(jL1B, l1L);
    code.patchRel32(jL1D, code.offset());
    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC9);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xC1);
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x7E); code.emit8(0xC0);
    code.emit8(0xC3);
    code.patchRel32(jL1Z, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    // aiReduce(rdi=a, rsi=mode 0=max 1=min 2=argmax 3=argmin) -> rax
    stubs.aiReduce = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F); // rcx = len
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
    code.emit8(0x0F); code.emit8(0x84); size_t jRedZ = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(16); // rdx = data
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x02); // xmm0 = best = data[0]
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xC0);                   // r8 = bestIdx = 0
    code.emit8(0xB8); code.emit32(1);                                       // i = 1
    size_t redL = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
    code.emit8(0x0F); code.emit8(0x83); size_t jRedD = code.offset(); code.emit32(0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x0C); code.emit8(0xC2); // xmm1 = data[i]
    code.emit8(0x40); code.emit8(0xF6); code.emit8(0xC6); code.emit8(0x01); // test sil, 1 (min mode)
    code.emit8(0x0F); code.emit8(0x85); size_t jRedMin = code.offset(); code.emit32(0);
    // max: xmm1 > xmm0
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x2E); code.emit8(0xC8);
    code.emit8(0x0F); code.emit8(0x86); size_t jRedSkip1 = code.offset(); code.emit32(0);
    code.emit8(0xE9); size_t jRedTake1 = code.offset(); code.emit32(0);
    code.patchRel32(jRedMin, code.offset());
    // min: xmm1 < xmm0
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x2E); code.emit8(0xC1);
    code.emit8(0x0F); code.emit8(0x86); size_t jRedSkip2 = code.offset(); code.emit32(0);
    code.patchRel32(jRedTake1, code.offset());
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x28); code.emit8(0xC1); // xmm0 = xmm1
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC0);                   // r8 = i
    code.patchRel32(jRedSkip1, code.offset());
    code.patchRel32(jRedSkip2, code.offset());
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    code.emit8(0xE9); size_t jRedB = code.offset(); code.emit32(0);
    code.patchRel32(jRedB, redL);
    code.patchRel32(jRedD, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xFE); code.emit8(2);
    code.emit8(0x0F); code.emit8(0x83); size_t jRedIdx = code.offset(); code.emit32(0);
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x7E); code.emit8(0xC0);
    code.emit8(0xC3);
    code.patchRel32(jRedIdx, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xC0); code.emit8(0xC3);
    code.patchRel32(jRedZ, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    // aiOneHot(rdi=idx, rsi=size) -> rax=ArrObj*
    stubs.aiOneHot = code.offset();
    code.emit8(0x53); code.emit8(0x48); code.emit8(0x89); code.emit8(0xFB); // rbx = idx
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xF7);                   // rdi = size
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x08);                   // rcx = size
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16);   // rdx = data
    code.emit8(0x31); code.emit8(0xF6);
    size_t ohL = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xCE);
    code.emit8(0x0F); code.emit8(0x83); size_t jOhD = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x04); code.emit8(0xF2); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6);
    code.emit8(0xE9); size_t jOhB = code.offset(); code.emit32(0);
    code.patchRel32(jOhB, ohL);
    code.patchRel32(jOhD, code.offset());
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xCB);
    code.emit8(0x0F); code.emit8(0x83); size_t jOhOut = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xB8); code.emit64(0x3FF0000000000000ULL); // 1.0
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x04); code.emit8(0xDA);
    code.patchRel32(jOhOut, code.offset());
    code.emit8(0x5B); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // Freestanding harness line I/O (Linux SYS_read fd 0 / SYS_write fd 1)
    // BSS counters at 0x602010: eof, linesRead, bytesRead, bytesWritten
    // -------------------------------------------------------------------------
    stubs.harnessWriteLine = code.offset();
    code.emit8(0x53); code.emit8(0x48); code.emit8(0x89); code.emit8(0xFB); // rbx = StrObj*
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x33);                   // rsi = ptr
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x53); code.emit8(8);    // rdx = len
    code.emit8(0xBF); code.emit32(1);                                       // fd = stdout
    code.emit8(0xB8); code.emit32(1);                                       // SYS_write
    code.emit8(0x0F); code.emit8(0x05);
    code.emitRel32Call(stubs.printNewline);
    // bytesWritten += len + 1
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x43); code.emit8(8);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2028ULL);
    code.emit8(0x49); code.emit8(0x01); code.emit8(0x03);
    code.emit8(0x5B); code.emit8(0xC3);

    stubs.harnessReadLine = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0xBF); code.emit32(4096);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = buf
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xED); // r13 = n = 0
    size_t hrL = code.offset();
    code.emit8(0x49); code.emit8(0x81); code.emit8(0xFD); code.emit32(4095);
    code.emit8(0x0F); code.emit8(0x83); size_t jHrDone = code.offset(); code.emit32(0);
    code.emit8(0x31); code.emit8(0xFF);                                     // fd = stdin
    code.emit8(0x4B); code.emit8(0x8D); code.emit8(0x34); code.emit8(0x2C); // rsi = r12 + r13
    code.emit8(0xBA); code.emit32(1);                                       // count = 1
    code.emit8(0x31); code.emit8(0xC0);                                     // SYS_read
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x8F); size_t jHrGot = code.offset(); code.emit32(0);
    // EOF
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2010ULL);
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0x03); code.emit32(1);
    code.emit8(0xE9); size_t jHrEof = code.offset(); code.emit32(0);
    code.patchRel32(jHrGot, code.offset());
    code.emit8(0x43); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x2C);
    code.emit8(0x3C); code.emit8('\n');
    code.emit8(0x0F); code.emit8(0x84); size_t jHrNl = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC5); // n++
    code.emit8(0xE9); size_t jHrB = code.offset(); code.emit32(0);
    code.patchRel32(jHrB, hrL);
    code.patchRel32(jHrDone, code.offset());
    code.patchRel32(jHrEof, code.offset());
    code.patchRel32(jHrNl, code.offset());
    // linesRead++, bytesRead += r13
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2018ULL);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x03);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2020ULL);
    code.emit8(0x4D); code.emit8(0x01); code.emit8(0x2B);
    code.emit8(0xBF); code.emit32(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x20);                   // obj->ptr = r12
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x68); code.emit8(8);    // obj->len = r13
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // sysGetEnv(rdi=nameStrObj*) -> rax=StrObj* value (walks envp at 0x602048)
    // -------------------------------------------------------------------------
    stubs.sysGetEnv = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x27);          // r12 = namePtr
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x6F); code.emit8(8); // r13 = nameLen
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2048ULL);
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x33);          // r14 = envp
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x84); size_t jEnvMiss0 = code.offset(); code.emit32(0);
    size_t envLoop = code.offset();
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x3E);          // r15 = *r14
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x84); size_t jEnvMiss1 = code.offset(); code.emit32(0);
    // compare namePtr[0..nameLen-1] == r15[0..nameLen-1] && r15[nameLen] == '='
    code.emit8(0x31); code.emit8(0xC9);
    size_t envCmp = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xE9);
    code.emit8(0x0F); code.emit8(0x83); size_t jEnvEq = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x0C);
    code.emit8(0x41); code.emit8(0x3A); code.emit8(0x04); code.emit8(0x0F);
    code.emit8(0x0F); code.emit8(0x85); size_t jEnvNext = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jEnvCmpB = code.offset(); code.emit32(0);
    code.patchRel32(jEnvCmpB, envCmp);
    code.patchRel32(jEnvEq, code.offset());
    code.emit8(0x43); code.emit8(0x80); code.emit8(0x3C); code.emit8(0x2F); code.emit8('=');
    code.emit8(0x0F); code.emit8(0x85); size_t jEnvNext2 = code.offset(); code.emit32(0);
    // match! valPtr = r15 + nameLen + 1
    code.emit8(0x4B); code.emit8(0x8D); code.emit8(0x5C); code.emit8(0x2F); code.emit8(1); // rbx = valPtr
    code.emit8(0x31); code.emit8(0xC9);
    size_t envLenL = code.offset();
    code.emit8(0x80); code.emit8(0x3C); code.emit8(0x0B); code.emit8(0);
    code.emit8(0x0F); code.emit8(0x84); size_t jEnvLenD = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);
    code.emit8(0xE9); size_t jEnvLenB = code.offset(); code.emit32(0);
    code.patchRel32(jEnvLenB, envLenL);
    code.patchRel32(jEnvLenD, code.offset());
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xCE); // r14 = valLen
    code.emit8(0xBF); code.emit32(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x18); // obj->ptr = valPtr
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x70); code.emit8(8); // obj->len = valLen
    code.emit8(0xE9); size_t jEnvRet = code.offset(); code.emit32(0);
    code.patchRel32(jEnvNext, code.offset());
    code.patchRel32(jEnvNext2, code.offset());
    code.emit8(0x49); code.emit8(0x83); code.emit8(0xC6); code.emit8(8);
    code.emit8(0xE9); size_t jEnvLoopB = code.offset(); code.emit32(0);
    code.patchRel32(jEnvLoopB, envLoop);
    code.patchRel32(jEnvMiss0, code.offset());
    code.patchRel32(jEnvMiss1, code.offset());
    emitHeapConstStr("", 0);
    code.patchRel32(jEnvRet, code.offset());
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // G012 Phase 3-4: Real harness metrics, AF_UNIX sockets, http Response/Stats
    // BSS layout: 0x602058=metricsMap, 0x602060=unixListenFd, 0x602068=unixClientFd, 0x602070=httpCompleted
    // -------------------------------------------------------------------------
    stubs.harnessMetricAdd = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = name
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = delta
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2058ULL);
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x33); // r14 = map
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xF6);
    code.emit8(0x0F); code.emit8(0x85); size_t jHmOk = code.offset(); code.emit32(0);
    code.emitRel32Call(stubs.mapAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2058ULL);
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x33);
    code.patchRel32(jHmOk, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7); // rdi = map
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE6); // rsi = name
    code.emit8(0xBA); code.emit32(1);                     // isStrKey = 1
    code.emitRel32Call(stubs.mapGet);
    code.emit8(0x4C); code.emit8(0x01); code.emit8(0xE8); // rax += delta
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    stubs.harnessMetricRender = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    emitHeapConstStr("", 0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = out
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2058ULL);
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x23); // r12 = map
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xE4);
    code.emit8(0x0F); code.emit8(0x84); size_t jMrDone0 = code.offset(); code.emit32(0);
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xF6); // r14 = i = 0
    size_t mrL = code.offset();
    code.emit8(0x4D); code.emit8(0x3B); code.emit8(0x34); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0x83); size_t jMrDone1 = code.offset(); code.emit32(0);
    code.emit8(0x4D); code.emit8(0x6B); code.emit8(0xFE); code.emit8(24);
    code.emit8(0x4D); code.emit8(0x03); code.emit8(0x7C); code.emit8(0x24); code.emit8(16);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x37); // rsi = key StrObj*
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    emitHeapConstStr(" ", 1);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x7F); code.emit8(8); // rdi = val
    code.emitRel32Call(stubs.intToStr);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    emitHeapConstStr("\n", 1);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6);
    code.emit8(0xE9); size_t jMrB = code.offset(); code.emit32(0);
    code.patchRel32(jMrB, mrL);
    code.patchRel32(jMrDone0, code.offset());
    code.patchRel32(jMrDone1, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // harnessListenUnix(rdi=pathStrObj*) -> rax=1/0 (AF_UNIX=1, SOCK_STREAM=1)
    stubs.harnessListenUnix = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(112); // sockaddr_un (110 bytes)
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = path StrObj*
    // zero sockaddr_un
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0xB9); code.emit32(112);
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xF3); code.emit8(0xAA);
    code.emit8(0x66); code.emit8(0xC7); code.emit8(0x04); code.emit8(0x24); code.emit8(1); code.emit8(0); // sun_family = AF_UNIX(1)
    // copy path into sun_path ([rsp+2]), cap 107
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x74); code.emit8(0x24); code.emit8(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4C); code.emit8(0x24); code.emit8(8);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xF9); code.emit8(107);
    code.emit8(0x0F); code.emit8(0x86); size_t jUpOk = code.offset(); code.emit32(0);
    code.emit8(0xB9); code.emit32(107);
    code.patchRel32(jUpOk, code.offset());
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x7C); code.emit8(0x24); code.emit8(2);
    code.emit8(0xF3); code.emit8(0xA4);
    // SYS_unlink(sun_path)
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x7C); code.emit8(0x24); code.emit8(2);
    code.emit8(0xB8); code.emit32(87); code.emit8(0x0F); code.emit8(0x05);
    // fd = SYS_socket(AF_UNIX=1, SOCK_STREAM=1, 0)
    code.emit8(0xBF); code.emit32(1);
    code.emit8(0xBE); code.emit32(1);
    code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0xB8); code.emit32(41); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jLuFail1 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = fd
    // SYS_bind(fd, &sockaddr_un, 110)
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(110);
    code.emit8(0xB8); code.emit32(49); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jLuFail2 = code.offset(); code.emit32(0);
    // SYS_listen(fd, 8)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xBE); code.emit32(8);
    code.emit8(0xB8); code.emit32(50); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jLuFail3 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2060ULL);
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x2B);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xE9); size_t jLuRet = code.offset(); code.emit32(0);
    code.patchRel32(jLuFail2, code.offset());
    code.patchRel32(jLuFail3, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jLuFail1, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jLuRet, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(112);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    stubs.harnessAcceptUnix = code.offset();
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2060ULL);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x3B);
    code.emit8(0x31); code.emit8(0xF6); code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0xB8); code.emit32(43); code.emit8(0x0F); code.emit8(0x05); // SYS_accept
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jAuFail = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2068ULL);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x03);
    code.emit8(0xB8); code.emit32(1); code.emit8(0xC3);
    code.patchRel32(jAuFail, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    stubs.harnessCloseUnix = code.offset();
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2068ULL);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x3B);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x8E); size_t jCu1 = code.offset(); code.emit32(0);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jCu1, code.offset());
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2060ULL);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x3B);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x8E); size_t jCu2 = code.offset(); code.emit32(0);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jCu2, code.offset());
    code.emit8(0xB8); code.emit32(1); code.emit8(0xC3);

    // httpMakeResponse(rdi=status, rsi=headers, rdx=body) -> rax=MapObj*
    stubs.httpMakeResponse = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = status
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = headers
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xD6); // r14 = body
    code.emitRel32Call(stubs.mapAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7); // r15 = map
    emitHeapConstStr("status", 6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE2);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    emitHeapConstStr("headers", 7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEA);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    emitHeapConstStr("body", 4);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF2);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF8);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    stubs.httpMakeStats = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x57);
    code.emitRel32Call(stubs.mapAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7);
    emitHeapConstStr("completed", 9);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2070ULL);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x13);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF8);
    code.emit8(0x41); code.emit8(0x5F);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // G012 Phase 5-6: Real aiRandU (SYS_getrandom), aiSoftmax (x87 exp),
    // clawCrawlFile (HTML <tag>text</tag>), clawSelect (tag matcher)
    // -------------------------------------------------------------------------
    stubs.aiRandU = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x53);
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = arr
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x1C); code.emit8(0x24); // rbx = len
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(16);
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xED); // r13 = i = 0
    size_t ruL = code.offset();
    code.emit8(0x49); code.emit8(0x39); code.emit8(0xDD);
    code.emit8(0x0F); code.emit8(0x83); size_t jRuD = code.offset(); code.emit32(0);
    // SYS_getrandom(rsp, 8, 0)
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0xBE); code.emit32(8);
    code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0xB8); code.emit32(318);
    code.emit8(0x0F); code.emit8(0x05);
    // u = ((raw >> 11) * (1.0 / 9007199254740992.0)) -> [0, 1)
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x04); code.emit8(0x24);
    code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE8); code.emit8(11);
    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC0); // xmm0 = (double)u53
    code.emit8(0x48); code.emit8(0xB8); code.emit64(0x3CA0000000000000ULL); // 2^-53
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC8);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC1);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(16);
    code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x04); code.emit8(0xEA);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC5);
    code.emit8(0xE9); size_t jRuB = code.offset(); code.emit32(0);
    code.patchRel32(jRuB, ruL);
    code.patchRel32(jRuD, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(16);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);
    code.emit8(0x5B); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // aiSoftmax(rdi=ArrObj*) -> rax=ArrObj* (numerically stable exp(x-max)/sum)
    stubs.aiSoftmax = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(24);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = in
    // maxVal = aiReduce(in, 0)
    code.emit8(0x31); code.emit8(0xF6);
    code.emitRel32Call(stubs.aiReduce);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x04); code.emit8(0x24); // [rsp] = maxBits
    // out = arrAlloc(in.len)
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0x24);
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = out
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xDB); // xmm3 = sum = 0
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x44); code.emit8(0x24); code.emit8(8); code.emit32(0); // [rsp+8] = sumBits
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xF6); // r14 = i = 0
    size_t smL1 = code.offset();
    code.emit8(0x4D); code.emit8(0x3B); code.emit8(0x34); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0x83); size_t jSmD1 = code.offset(); code.emit32(0);
    // x = in[i] - maxVal -> x87 exp(x) = 2^(x * log2(e))
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x74); code.emit8(0x24); code.emit8(16);
    code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0xF6);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0x04); code.emit8(0x24); // xmm0 -= max
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0xDD); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // fld qword [rsp+16]
    code.emit8(0xD9); code.emit8(0xEA);                                   // fldl2e
    code.emit8(0xDE); code.emit8(0xC9);                                   // fmulp (st0 = y)
    code.emit8(0xD9); code.emit8(0xC0);                                   // fld st0
    code.emit8(0xD9); code.emit8(0xFC);                                   // frndint (intPart)
    code.emit8(0xD9); code.emit8(0xC9);                                   // fxch
    code.emit8(0xD8); code.emit8(0xE1);                                   // fsub st0, st1 (frac)
    code.emit8(0xD9); code.emit8(0xF0);                                   // f2xm1
    code.emit8(0xD9); code.emit8(0xE8);                                   // fld1
    code.emit8(0xDE); code.emit8(0xC1);                                   // faddp
    code.emit8(0xD9); code.emit8(0xFD);                                   // fscale
    code.emit8(0xDD); code.emit8(0xD9);                                   // fstp st1
    code.emit8(0xDD); code.emit8(0x5C); code.emit8(0x24); code.emit8(16); // fstp [rsp+16]
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x55); code.emit8(16);
    code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x04); code.emit8(0xF2);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6);
    code.emit8(0xE9); size_t jSmB1 = code.offset(); code.emit32(0);
    code.patchRel32(jSmB1, smL1);
    code.patchRel32(jSmD1, code.offset());
    // normalize by sum
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x4C); code.emit8(0x24); code.emit8(8);
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xF6);
    size_t smL2 = code.offset();
    code.emit8(0x4D); code.emit8(0x3B); code.emit8(0x34); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0x83); size_t jSmD2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x55); code.emit8(16);
    code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0xF2);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xC1);
    code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x04); code.emit8(0xF2);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6);
    code.emit8(0xE9); size_t jSmB2 = code.offset(); code.emit32(0);
    code.patchRel32(jSmB2, smL2);
    code.patchRel32(jSmD2, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(24);
    code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // clawCrawlFile(rdi=pathStrObj*) -> rax=ArrObj* of MapObj* {"tag","text","attrs"}
    stubs.clawCrawlFile = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emitRel32Call(stubs.fileRead);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = html StrObj*
    code.emit8(0x31); code.emit8(0xFF);
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = elements
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24); // r14 = ptr
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x7C); code.emit8(0x24); code.emit8(8); // r15 = len
    code.emit8(0x31); code.emit8(0xDB); // rbx = i = 0
    size_t clL = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xFB);
    code.emit8(0x0F); code.emit8(0x83); size_t jClDone = code.offset(); code.emit32(0);
    // find '<'
    code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x1E);
    code.emit8(0x3C); code.emit8('<');
    code.emit8(0x0F); code.emit8(0x84); size_t jClOpen = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9); size_t jClB1 = code.offset(); code.emit32(0);
    code.patchRel32(jClB1, clL);
    code.patchRel32(jClOpen, code.offset());
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3); // skip '<'
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xFB);
    code.emit8(0x0F); code.emit8(0x83); size_t jClDone2 = code.offset(); code.emit32(0);
    // skip closing/comment/doctype tags starting with '/', '!', '?'
    code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x1E);
    code.emit8(0x3C); code.emit8('/');
    code.emit8(0x0F); code.emit8(0x84); size_t jClSkipTag1 = code.offset(); code.emit32(0);
    code.emit8(0x3C); code.emit8('!');
    code.emit8(0x0F); code.emit8(0x84); size_t jClSkipTag2 = code.offset(); code.emit32(0);
    code.emit8(0x3C); code.emit8('?');
    code.emit8(0x0F); code.emit8(0x84); size_t jClSkipTag3 = code.offset(); code.emit32(0);
    // tagStart = rbx; advance until ' ', '\t', '\n', '>', '/'
    code.emit8(0x53); // push tagStart
    size_t clTagL = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xFB);
    code.emit8(0x0F); code.emit8(0x83); size_t jClTagD1 = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x1E);
    code.emit8(0x3C); code.emit8('>'); code.emit8(0x0F); code.emit8(0x84); size_t jClTagD2 = code.offset(); code.emit32(0);
    code.emit8(0x3C); code.emit8(' '); code.emit8(0x0F); code.emit8(0x84); size_t jClTagD3 = code.offset(); code.emit32(0);
    code.emit8(0x3C); code.emit8('/'); code.emit8(0x0F); code.emit8(0x84); size_t jClTagD4 = code.offset(); code.emit32(0);
    code.emit8(0x3C); code.emit8('\n'); code.emit8(0x0F); code.emit8(0x84); size_t jClTagD5 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9); size_t jClTagB = code.offset(); code.emit32(0);
    code.patchRel32(jClTagB, clTagL);
    code.patchRel32(jClTagD1, code.offset());
    code.patchRel32(jClTagD2, code.offset());
    code.patchRel32(jClTagD3, code.offset());
    code.patchRel32(jClTagD4, code.offset());
    code.patchRel32(jClTagD5, code.offset());
    code.emit8(0x5E); // rsi = tagStart
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDA);
    code.emit8(0x48); code.emit8(0x29); code.emit8(0xF2); // rdx = tagLen
    // build tag StrObj*
    code.emit8(0x56); code.emit8(0x52);
    code.emit8(0xBF); code.emit32(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x5A); code.emit8(0x5E);
    code.emit8(0x4D); code.emit8(0x8D); code.emit8(0x0C); code.emit8(0x36); // r9 = r14 + rsi
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x08);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x50); code.emit8(8);
    code.emit8(0x50); // push tagStr
    // advance to '>'
    size_t clGtL = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xFB);
    code.emit8(0x0F); code.emit8(0x83); size_t jClGtD = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x1E);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0x3C); code.emit8('>');
    code.emit8(0x0F); code.emit8(0x85); size_t jClGtB = code.offset(); code.emit32(0);
    code.patchRel32(jClGtB, clGtL);
    code.patchRel32(jClGtD, code.offset());
    // Scan inner text from rbx until '<' or EOF
    code.emit8(0x53); // push textStart
    size_t clTxL = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xFB);
    code.emit8(0x0F); code.emit8(0x83); size_t jClTxD1 = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x1E);
    code.emit8(0x3C); code.emit8('<');
    code.emit8(0x0F); code.emit8(0x84); size_t jClTxD2 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9); size_t jClTxB = code.offset(); code.emit32(0);
    code.patchRel32(jClTxB, clTxL);
    code.patchRel32(jClTxD1, code.offset());
    code.patchRel32(jClTxD2, code.offset());
    code.emit8(0x5E); // rsi = textStart
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDA);
    code.emit8(0x48); code.emit8(0x29); code.emit8(0xF2); // rdx = textLen
    code.emit8(0x56); code.emit8(0x52);
    code.emit8(0xBF); code.emit32(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x5A); code.emit8(0x5E);
    code.emit8(0x4D); code.emit8(0x8D); code.emit8(0x0C); code.emit8(0x36); // r9 = r14 + rsi
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x08);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x50); code.emit8(8);
    code.emit8(0x50); // push textStr
    // build MapObj* {"tag": tagStr, "text": textStr, "attrs": {}}
    code.emitRel32Call(stubs.mapAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = elem map
    // pop textStr into r11? Keep on stack via r10? Better: pop textStr into stack slot via swap
    code.emit8(0x41); code.emit8(0x5A); // r10 = textStr (wait: mapSet may clobber r10! save via rcx? No, save textStr in push after tagStr!)
    // Actually: stack top is [tagStr, textStr] -> pop textStr, pop tagStr, push textStr, push tagStr!
    code.emit8(0x5A); // rdx = tagStr
    code.emit8(0x41); code.emit8(0x52); // push r10 (textStr)
    code.emit8(0x52); // push tagStr
    emitHeapConstStr("tag", 3);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x5A);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    emitHeapConstStr("text", 4);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x5A); // rdx = textStr
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    code.emitRel32Call(stubs.mapAlloc);
    code.emit8(0x50);
    emitHeapConstStr("attrs", 5);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x5A);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE6);
    code.emitRel32Call(stubs.arrPush);
    code.emit8(0xE9); size_t jClNext = code.offset(); code.emit32(0);
    code.patchRel32(jClNext, clL);
    code.patchRel32(jClSkipTag1, code.offset());
    code.patchRel32(jClSkipTag2, code.offset());
    code.patchRel32(jClSkipTag3, code.offset());
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9); size_t jClSkipB = code.offset(); code.emit32(0);
    code.patchRel32(jClSkipB, clL);
    code.patchRel32(jClDone, code.offset());
    code.patchRel32(jClDone2, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // clawSelect(rdi=elementsArr, rsi=selectorStr) -> rax=ArrObj* (tag match)
    stubs.clawSelect = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = elements
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = selector
    code.emit8(0x31); code.emit8(0xFF);
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6); // r14 = out
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xFF); // r15 = i = 0
    size_t csL = code.offset();
    code.emit8(0x4D); code.emit8(0x3B); code.emit8(0x3C); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0x83); size_t jCsD = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x4A); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0xF8); // rdi = elem map
    code.emit8(0x57);
    emitHeapConstStr("tag", 3);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x5F);
    code.emit8(0xBA); code.emit32(1);
    code.emitRel32Call(stubs.mapGet);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE);
    code.emitRel32Call(stubs.strEq);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x84); size_t jCsNo = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
    code.emit8(0x4A); code.emit8(0x8B); code.emit8(0x34); code.emit8(0xF8);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);
    code.emitRel32Call(stubs.arrPush);
    code.patchRel32(jCsNo, code.offset());
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC7);
    code.emit8(0xE9); size_t jCsB = code.offset(); code.emit32(0);
    code.patchRel32(jCsB, csL);
    code.patchRel32(jCsD, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF0);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // G012 Phase 7-8: Real AF_INET TCP loopback socket + harness.logEvent JSON
    // BSS: 0x602078 = httpListenFd
    // -------------------------------------------------------------------------
    stubs.httpListenTcp = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(32); // sockaddr_in(16) + addrlen(4) + opt(4)
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = port
    // fd = SYS_socket(AF_INET=2, SOCK_STREAM=1, 0)
    code.emit8(0xBF); code.emit32(2);
    code.emit8(0xBE); code.emit32(1);
    code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0xB8); code.emit32(41); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jHtFail = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = fd
    // SO_REUSEADDR = 1 (SYS_setsockopt=54, SOL_SOCKET=1, SO_REUSEADDR=2)
    code.emit8(0xC7); code.emit8(0x44); code.emit8(0x24); code.emit8(20); code.emit32(1);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xBE); code.emit32(1);
    code.emit8(0xBA); code.emit32(2);
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x54); code.emit8(0x24); code.emit8(20);
    code.emit8(0x41); code.emit8(0xB8); code.emit32(4);
    code.emit8(0xB8); code.emit32(54); code.emit8(0x0F); code.emit8(0x05);
    // SO_REUSEPORT = 1 (SO_REUSEPORT=15) for multi-process core scaling
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xBE); code.emit32(1);
    code.emit8(0xBA); code.emit32(15);
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x54); code.emit8(0x24); code.emit8(20);
    code.emit8(0x41); code.emit8(0xB8); code.emit32(4);
    code.emit8(0xB8); code.emit32(54); code.emit8(0x0F); code.emit8(0x05);
    // Build sockaddr_in {family=2, port=htons(r12), addr=127.0.0.1 (0x0100007F), zero}
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x04); code.emit8(0x24); code.emit32(0);
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x44); code.emit8(0x24); code.emit8(8); code.emit32(0);
    code.emit8(0x66); code.emit8(0xC7); code.emit8(0x04); code.emit8(0x24); code.emit8(2); code.emit8(0);
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xE0); // eax = port
    code.emit8(0x86); code.emit8(0xC4);                   // xchg al, ah (htons)
    code.emit8(0x66); code.emit8(0x89); code.emit8(0x44); code.emit8(0x24); code.emit8(2);
    code.emit8(0xC7); code.emit8(0x44); code.emit8(0x24); code.emit8(4); code.emit32(0x0100007Fu);
    // SYS_bind(fd, &sockaddr_in, 16)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(16);
    code.emit8(0xB8); code.emit32(49); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jHtClose = code.offset(); code.emit32(0);
    // SYS_listen(fd, 16)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xBE); code.emit32(16);
    code.emit8(0xB8); code.emit32(50); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jHtClose2 = code.offset(); code.emit32(0);
    // Save fd at 0x602078
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2078ULL);
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x2B);
    // SYS_getsockname(fd, &sockaddr_in, &addrlen)
    code.emit8(0xC7); code.emit8(0x44); code.emit8(0x24); code.emit8(16); code.emit32(16);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x54); code.emit8(0x24); code.emit8(16);
    code.emit8(0xB8); code.emit32(51); code.emit8(0x0F); code.emit8(0x05);
    // return ntohs(sin_port)
    code.emit8(0x0F); code.emit8(0xB7); code.emit8(0x44); code.emit8(0x24); code.emit8(2);
    code.emit8(0x86); code.emit8(0xC4);
    code.emit8(0xE9); size_t jHtDone = code.offset(); code.emit32(0);
    code.patchRel32(jHtClose, code.offset());
    code.patchRel32(jHtClose2, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jHtFail, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jHtDone, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(32);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    stubs.httpStopTcp = code.offset();
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2078ULL);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x3B);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x8E); size_t jHsDone = code.offset(); code.emit32(0);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2078ULL);
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0x03); code.emit32(0);
    code.patchRel32(jHsDone, code.offset());
    code.emit8(0xB8); code.emit32(1); code.emit8(0xC3);

    // harnessLogEvent(rdi=level, rsi=event, rdx=fieldsMap) -> writes JSON line + returns 1
    stubs.harnessLogEvent = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = level
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = event
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xD6); // r14 = fieldsMap
    emitHeapConstStr("{\"level\":\"", 10);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE6);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x50);
    emitHeapConstStr("\",\"event\":\"", 11);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x5F);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x50);
    emitHeapConstStr("\",\"fields\":", 11);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x5F);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x50);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);
    code.emitRel32Call(stubs.jsonMapStringify);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x5F);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x50);
    emitHeapConstStr("}", 1);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x5F);
    code.emitRel32Call(stubs.strConcat);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emitRel32Call(stubs.harnessWriteLine);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // G013 P1.1-P1.3: Bounded arena reclaim, SYS_clone/SYS_futex concurrency,
    // and HTTP/1.1 request parser + compiled-function route dispatch table.
    // BSS: 0x602080=arenaMark, 0x602090=routeCount, 0x602100=routes[32]*24
    // -------------------------------------------------------------------------
    stubs.arenaMark = code.offset();
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x03); // rax = heapCur
    code.emit8(0xC3);

    stubs.arenaReset = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF); // if (mark == 0) skip
    code.emit8(0x0F); code.emit8(0x84); size_t jArZero = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4B); code.emit8(8); // rcx = heapEnd
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xCF);
    code.emit8(0x0F); code.emit8(0x87); size_t jArSkip = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x3B); // heapCur = mark
    code.patchRel32(jArZero, code.offset());
    code.patchRel32(jArSkip, code.offset());
    code.emit8(0xB8); code.emit32(1); code.emit8(0xC3);

    stubs.futexWait = code.offset();
    // SYS_futex(uaddr=rdi, op=FUTEX_WAIT(0), val=esi, timeout=0, uaddr2=0, val3=0)
    code.emit8(0x89); code.emit8(0xF2); // edx = expected
    code.emit8(0x31); code.emit8(0xF6); // esi = FUTEX_WAIT (0)
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xD2); // r10 = 0
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xC0); // r8 = 0
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xC9); // r9 = 0
    code.emit8(0xB8); code.emit32(202); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0xC3);

    stubs.futexWake = code.offset();
    // SYS_futex(uaddr=rdi, op=FUTEX_WAKE(1), val=esi, timeout=0, uaddr2=0, val3=0)
    code.emit8(0x89); code.emit8(0xF2); // edx = count
    code.emit8(0xBE); code.emit32(1);   // esi = FUTEX_WAKE (1)
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xC9);
    code.emit8(0xB8); code.emit32(202); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0xC3);

    // threadSpawn(rdi=fnPtr, rsi=arg) -> rax=tid (SYS_clone CLONE_VM|FS|FILES|SIGHAND|THREAD)
    stubs.threadSpawn = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = fnPtr
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5); // r13 = arg
    // mmap 64 KB stack: SYS_mmap(0, 65536, PROT_RW=3, MAP_PRIV|ANON=0x22, -1, 0)
    code.emit8(0x31); code.emit8(0xFF);
    code.emit8(0xBE); code.emit32(65536);
    code.emit8(0xBA); code.emit32(3);
    code.emit8(0x41); code.emit8(0xBA); code.emit32(0x22);
    code.emit8(0x49); code.emit8(0xC7); code.emit8(0xC0); code.emit32(0xFFFFFFFFu);
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xC9);
    code.emit8(0xB8); code.emit32(9); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jTsFail = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0xB0); code.emit32(65520); // rsi = top of stack
    code.emit8(0xBF); code.emit32(0x10F00u); // CLONE_VM|FS|FILES|SIGHAND|THREAD
    code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xB8); code.emit32(56); code.emit8(0x0F); code.emit8(0x05); // SYS_clone
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x85); size_t jTsParent = code.offset(); code.emit32(0);
    // Child thread: fnPtr(arg), then SYS_exit(0)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x41); code.emit8(0xFF); code.emit8(0xD4); // call r12
    code.emit8(0x31); code.emit8(0xFF);
    code.emit8(0xB8); code.emit32(60); code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jTsParent, code.offset());
    code.patchRel32(jTsFail, code.offset());
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // httpParseRequest(rdi=rawStrObj*) -> rax=MapObj* {"method", "path", "body"}
    stubs.httpParseRequest = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x27);          // r12 = ptr
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x6F); code.emit8(8); // r13 = len
    code.emitRel32Call(stubs.mapAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6);          // r14 = map
    // scan method until ' '
    code.emit8(0x31); code.emit8(0xDB); // rbx = i = 0
    size_t hmL = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xEB);
    code.emit8(0x0F); code.emit8(0x83); size_t jHmD = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x80); code.emit8(0x3C); code.emit8(0x1C); code.emit8(' ');
    code.emit8(0x0F); code.emit8(0x84); size_t jHmSp = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9); size_t jHmB = code.offset(); code.emit32(0);
    code.patchRel32(jHmB, hmL);
    code.patchRel32(jHmD, code.offset());
    code.patchRel32(jHmSp, code.offset());
    // method StrObj* = (r12, rbx)
    code.emit8(0xBF); code.emit32(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x20);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x58); code.emit8(8);
    code.emit8(0x50);
    emitHeapConstStr("method", 6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x5A);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    // skip ' '
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xEB);
    code.emit8(0x0F); code.emit8(0x83); size_t jHpStart0 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.patchRel32(jHpStart0, code.offset());
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xDF); // r15 = pathStart
    size_t hpL = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xEB);
    code.emit8(0x0F); code.emit8(0x83); size_t jHpD1 = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x1C);
    code.emit8(0x3C); code.emit8(' '); code.emit8(0x0F); code.emit8(0x84); size_t jHpD2 = code.offset(); code.emit32(0);
    code.emit8(0x3C); code.emit8('\r'); code.emit8(0x0F); code.emit8(0x84); size_t jHpD3 = code.offset(); code.emit32(0);
    code.emit8(0x3C); code.emit8('\n'); code.emit8(0x0F); code.emit8(0x84); size_t jHpD4 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC3);
    code.emit8(0xE9); size_t jHpB = code.offset(); code.emit32(0);
    code.patchRel32(jHpB, hpL);
    code.patchRel32(jHpD1, code.offset());
    code.patchRel32(jHpD2, code.offset());
    code.patchRel32(jHpD3, code.offset());
    code.patchRel32(jHpD4, code.offset());
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDA);
    code.emit8(0x4C); code.emit8(0x29); code.emit8(0xFA); // rdx = pathLen
    code.emit8(0x52);
    code.emit8(0xBF); code.emit32(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x5A);
    code.emit8(0x4F); code.emit8(0x8D); code.emit8(0x0C); code.emit8(0x3C); // r9 = r12 + r15
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0x08);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x50); code.emit8(8);
    code.emit8(0x50);
    emitHeapConstStr("path", 4);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0x5A);
    code.emit8(0xB9); code.emit32(1);
    code.emitRel32Call(stubs.mapSet);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF0);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // httpRouteRegister(rdi=method, rsi=path, rdx=fnPtr) -> rax=1/0
    stubs.httpRouteRegister = code.offset();
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2090ULL);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0B); // rcx = count
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xF9); code.emit8(32);
    code.emit8(0x0F); code.emit8(0x83); size_t jRrFull = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x6B); code.emit8(0xC1); code.emit8(24);
    code.emit8(0x49); code.emit8(0xBA); code.emit64(kElfBssAddr + 0x2100ULL);
    code.emit8(0x4C); code.emit8(0x01); code.emit8(0xD0);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x38);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x70); code.emit8(8);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x50); code.emit8(16);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0x03);
    code.emit8(0xB8); code.emit32(1); code.emit8(0xC3);
    code.patchRel32(jRrFull, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    // httpRouteDispatch(rdi=reqMap) -> rax=handlerResult
    stubs.httpRouteDispatch = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = reqMap
    emitHeapConstStr("method", 6);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0xBA); code.emit32(1);
    code.emitRel32Call(stubs.mapGet);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = method
    emitHeapConstStr("path", 4);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0xBA); code.emit32(1);
    code.emitRel32Call(stubs.mapGet);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6); // r14 = path
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xFF); // r15 = i = 0
    size_t rdL = code.offset();
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2090ULL);
    code.emit8(0x4D); code.emit8(0x3B); code.emit8(0x3B);
    code.emit8(0x0F); code.emit8(0x83); size_t jRdMiss = code.offset(); code.emit32(0);
    code.emit8(0x4D); code.emit8(0x6B); code.emit8(0xC7); code.emit8(24);
    code.emit8(0x49); code.emit8(0xBA); code.emit64(kElfBssAddr + 0x2100ULL);
    code.emit8(0x4D); code.emit8(0x01); code.emit8(0xD0); // r8 = &routes[i]
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x38); // rdi = route.method
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE);
    code.emitRel32Call(stubs.strEq);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x84); size_t jRdNext = code.offset(); code.emit32(0);
    code.emit8(0x4D); code.emit8(0x6B); code.emit8(0xC7); code.emit8(24);
    code.emit8(0x49); code.emit8(0xBA); code.emit64(kElfBssAddr + 0x2100ULL);
    code.emit8(0x4D); code.emit8(0x01); code.emit8(0xD0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x78); code.emit8(8); // rdi = route.path
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF6);
    code.emitRel32Call(stubs.strEq);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x84); size_t jRdNext2 = code.offset(); code.emit32(0);
    // Match! call route.fnPtr(reqMap)
    code.emit8(0x4D); code.emit8(0x6B); code.emit8(0xC7); code.emit8(24);
    code.emit8(0x49); code.emit8(0xBA); code.emit64(kElfBssAddr + 0x2100ULL);
    code.emit8(0x4D); code.emit8(0x01); code.emit8(0xD0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x40); code.emit8(16);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0xFF); code.emit8(0xD0);
    code.emit8(0xE9); size_t jRdRet = code.offset(); code.emit32(0);
    code.patchRel32(jRdNext, code.offset());
    code.patchRel32(jRdNext2, code.offset());
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC7);
    code.emit8(0xE9); size_t jRdB = code.offset(); code.emit32(0);
    code.patchRel32(jRdB, rdL);
    code.patchRel32(jRdMiss, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jRdRet, code.offset());
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // aiSilu(rdi=ArrObj*) -> rax=ArrObj* (x / (1 + exp(-x)) using x87 exp)
    // -------------------------------------------------------------------------
    stubs.aiSilu = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(16);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = in
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0x24);
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = out
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xF6); // r14 = i = 0
    size_t siL = code.offset();
    code.emit8(0x4D); code.emit8(0x3B); code.emit8(0x34); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0x83); size_t jSiD = code.offset(); code.emit32(0);
    // x = in[i] -> [rsp], -x -> [rsp+8]
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x74); code.emit8(0x24); code.emit8(16);
    code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0xF6);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x04); code.emit8(0x24);
    code.emit8(0x48); code.emit8(0xB9); code.emit64(0x8000000000000000ULL);
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x7E); code.emit8(0xC0);
    code.emit8(0x48); code.emit8(0x31); code.emit8(0xC8);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    // exp(-x) via x87
    code.emit8(0xDD); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0xD9); code.emit8(0xEA); // fldl2e
    code.emit8(0xDE); code.emit8(0xC9); // fmulp
    code.emit8(0xD9); code.emit8(0xC0); // fld st0
    code.emit8(0xD9); code.emit8(0xFC); // frndint
    code.emit8(0xD9); code.emit8(0xC9); // fxch
    code.emit8(0xD8); code.emit8(0xE1); // fsub st0, st1
    code.emit8(0xD9); code.emit8(0xF0); // f2xm1
    code.emit8(0xD9); code.emit8(0xE8); // fld1
    code.emit8(0xDE); code.emit8(0xC1); // faddp
    code.emit8(0xD9); code.emit8(0xFD); // fscale
    code.emit8(0xDD); code.emit8(0xD9); // fstp st1
    code.emit8(0xD9); code.emit8(0xE8); // fld1
    code.emit8(0xDE); code.emit8(0xC1); // 1 + exp(-x)
    code.emit8(0xDD); code.emit8(0x5C); code.emit8(0x24); code.emit8(8);
    // out[i] = x / (1 + exp(-x))
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0x24);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x55); code.emit8(16);
    code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x04); code.emit8(0xF2);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6);
    code.emit8(0xE9); size_t jSiB = code.offset(); code.emit32(0);
    code.patchRel32(jSiB, siL);
    code.patchRel32(jSiD, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(16);
    code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // aiGelu(rdi=ArrObj*) -> rax=ArrObj*
    // 0.5 * x * (1 + tanh(sqrt(2/pi) * (x + 0.044715 * x^3)))
    // where tanh(u) = (exp(2u) - 1) / (exp(2u) + 1) via x87 exp.
    // -------------------------------------------------------------------------
    stubs.aiGelu = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(32);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC); // r12 = in
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0x24);
    code.emitRel32Call(stubs.arrAlloc);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = out
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xF6); // r14 = i = 0
    size_t geL = code.offset();
    code.emit8(0x4D); code.emit8(0x3B); code.emit8(0x34); code.emit8(0x24);
    code.emit8(0x0F); code.emit8(0x83); size_t jGeD = code.offset(); code.emit32(0);
    // xmm0 = x; save at [rsp]
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x74); code.emit8(0x24); code.emit8(16);
    code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0xF6);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x04); code.emit8(0x24);
    // x2 = x*x, x3 = x2*x, inner = 2.0 * sqrt(2/pi) * (x + 0.044715 * x3)
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x28); code.emit8(0xC8); // xmm1 = x
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC8); // x2
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC8); // x3
    code.emit8(0x48); code.emit8(0xB8); code.emit64(0x3FA6E4540A59B349ULL); // 0.044715
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xD0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xCA); // 0.044715 * x3
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0x0C); code.emit8(0x24); // + x
    code.emit8(0x48); code.emit8(0xB8); code.emit64(0x3FF9884533D43651ULL); // 2 * sqrt(2/pi) = 1.5957691216057308
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xD0);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xCA); // 2u
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x4C); code.emit8(0x24); code.emit8(8);
    // e = exp(2u) via x87
    code.emit8(0xDD); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0xD9); code.emit8(0xEA);
    code.emit8(0xDE); code.emit8(0xC9);
    code.emit8(0xD9); code.emit8(0xC0);
    code.emit8(0xD9); code.emit8(0xFC);
    code.emit8(0xD9); code.emit8(0xC9);
    code.emit8(0xD8); code.emit8(0xE1);
    code.emit8(0xD9); code.emit8(0xF0);
    code.emit8(0xD9); code.emit8(0xE8);
    code.emit8(0xDE); code.emit8(0xC1);
    code.emit8(0xD9); code.emit8(0xFD);
    code.emit8(0xDD); code.emit8(0xD9);
    code.emit8(0xDD); code.emit8(0x5C); code.emit8(0x24); code.emit8(8);
    // 0.5 * (1 + (e - 1)/(e + 1)) == e / (e + 1) !
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x44); code.emit8(0x24); code.emit8(8); // xmm0 = e
    code.emit8(0x48); code.emit8(0xB8); code.emit64(0x3FF0000000000000ULL); // 1.0
    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xD0);
    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x28); code.emit8(0xC8);
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xCA); // e + 1
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xC1); // e / (e + 1)
    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0x04); code.emit8(0x24); // x * (e / (e + 1))
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x55); code.emit8(16);
    code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x04); code.emit8(0xF2);
    code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6);
    code.emit8(0xE9); size_t jGeB = code.offset(); code.emit32(0);
    code.patchRel32(jGeB, geL);
    code.patchRel32(jGeD, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(32);
    code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // fileAppend(rdi=path, rsi=body) -> rax=1/0 (O_WRONLY | O_CREAT | O_APPEND)
    // -------------------------------------------------------------------------
    stubs.fileAppend = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF4); // r12 = body
    code.emitRel32Call(stubs.toCStr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = cpath
    code.emit8(0xBE); code.emit32(0x441);                 // O_WRONLY | O_CREAT | O_APPEND
    code.emit8(0xBA); code.emit32(0644);                  // mode 0644
    code.emit8(0xB8); code.emit32(2);                     // SYS_open
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jFaFail = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = fd
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24); // rsi = body->ptr
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(8); // rdx = body->len
    code.emit8(0xB8); code.emit32(1);                     // SYS_write
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xB8); code.emit32(3);                     // SYS_close
    code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xE9); size_t jFaDone = code.offset(); code.emit32(0);
    code.patchRel32(jFaFail, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jFaDone, code.offset());
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // cryptoHexEncode(rdi=StrObj*) -> rax=StrObj* (lowercase hex)
    // -------------------------------------------------------------------------
    stubs.cryptoHexEncode = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x27);       // r12 = in->ptr
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x6F); code.emit8(8); // r13 = in->len
    code.emit8(0x4B); code.emit8(0x8D); code.emit8(0x7C); code.emit8(0x2D); code.emit8(16); // rdi = r13 + r13 + 16
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6);       // r14 = out StrObj*
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x48); code.emit8(16); // rcx = out->ptr
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x0E);       // out->ptr = rcx
    code.emit8(0x4B); code.emit8(0x8D); code.emit8(0x54); code.emit8(0x2D); code.emit8(0); // rdx = r13 * 2
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x56); code.emit8(8); // out->len = r13 * 2
    code.emit8(0x31); code.emit8(0xD2);                         // rdx = i = 0
    size_t jHxLoop = code.offset();
    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xEA);       // cmp rdx, r13
    code.emit8(0x0F); code.emit8(0x83); size_t jHxDone = code.offset(); code.emit32(0);
    code.emit8(0x41); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x14); // eax = byte in[i]
    // high nibble
    code.emit8(0x89); code.emit8(0xC6);                         // esi = eax
    code.emit8(0xC1); code.emit8(0xEE); code.emit8(4);          // esi >>= 4
    code.emit8(0x83); code.emit8(0xFE); code.emit8(10);
    code.emit8(0x72); code.emit8(5);                            // jb +5
    code.emit8(0x83); code.emit8(0xC6); code.emit8(0x57);       // 'a' - 10 (3 bytes)
    code.emit8(0xEB); code.emit8(3);                            // jmp +3 (2 bytes)
    code.emit8(0x83); code.emit8(0xC6); code.emit8(0x30);       // '0' (3 bytes)
    code.emit8(0x40); code.emit8(0x88); code.emit8(0x31);       // [rcx] = sil
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);       // rcx++
    // low nibble
    code.emit8(0x83); code.emit8(0xE0); code.emit8(0x0F);       // eax &= 0x0f
    code.emit8(0x83); code.emit8(0xF8); code.emit8(10);
    code.emit8(0x72); code.emit8(5);
    code.emit8(0x83); code.emit8(0xC0); code.emit8(0x57);       // add eax, 0x57 -> 83 C0 57 (3 bytes!)
    code.emit8(0xEB); code.emit8(3);                            // jmp +3 (2 bytes)
    code.emit8(0x83); code.emit8(0xC0); code.emit8(0x30);       // add eax, 0x30 -> 83 C0 30 (3 bytes!)
    code.emit8(0x88); code.emit8(0x01);                         // [rcx] = al
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);       // rcx++
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC2);       // i++
    code.emit8(0xE9); size_t jHxBack = code.offset(); code.emit32(0);
    code.patchRel32(jHxBack, jHxLoop);
    code.patchRel32(jHxDone, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF0);       // return out
    code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // cryptoConstantTimeEqual(rdi=StrObj* a, rsi=StrObj* b) -> rax=1/0
    // -------------------------------------------------------------------------
    stubs.cryptoConstantTimeEqual = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x4F); code.emit8(8);  // rcx = a->len
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x56); code.emit8(8);  // rdx = b->len
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC8);                 // r8 = a->len
    code.emit8(0x49); code.emit8(0x31); code.emit8(0xD0);                 // r8 = lenA ^ lenB (diff accumulator)
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xD1);                 // if lenB < lenA: rcx = lenB
    code.emit8(0x48); code.emit8(0x0F); code.emit8(0x47); code.emit8(0xCA); // cmova rcx, rdx
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3F);                 // rdi = a->ptr
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x36);                 // rsi = b->ptr
    code.emit8(0x31); code.emit8(0xC0);                                   // rax = i = 0
    size_t jCtLoop = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);                 // cmp i, minLen
    code.emit8(0x0F); code.emit8(0x83); size_t jCtDone = code.offset(); code.emit32(0);
    code.emit8(0x44); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x0C); code.emit8(0x07); // r9d = a[i]
    code.emit8(0x44); code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x14); code.emit8(0x06); // r10d = b[i]
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xD1);                 // r9d ^= r10d
    code.emit8(0x4D); code.emit8(0x09); code.emit8(0xC8);                 // r8 |= r9
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);                 // i++
    code.emit8(0xEB); code.emit8(static_cast<uint8_t>(static_cast<int8_t>(jCtLoop - (code.offset() + 1))));
    code.patchRel32(jCtDone, code.offset());
    code.emit8(0x4D); code.emit8(0x85); code.emit8(0xC0);                 // test r8, r8
    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0);                 // sete al
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);                 // movzx eax, al
    code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // syncMutexCreate / syncMutexLock / syncMutexUnlock
    // BSS: 0x2400 = nextHandle (uint64_t), 0x2408 = 64 x uint64_t lock words
    // -------------------------------------------------------------------------
    stubs.syncMutexCreate = code.offset();
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2400ULL);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xF0); code.emit8(0x49); code.emit8(0x0F); code.emit8(0xC1); code.emit8(0x03); // lock xadd [r11], rax
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);                 // rax = old + 1 (1..64)
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xF8); code.emit8(64);
    code.emit8(0x76); code.emit8(3);
    code.emit8(0x31); code.emit8(0xC0);                                   // overflow -> 0
    code.emit8(0xC3);
    code.emit8(0xC3);

    stubs.syncMutexLock = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);                 // test rdi, rdi
    code.emit8(0x0F); code.emit8(0x8E); size_t jLkBad1 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xFF); code.emit8(64);
    code.emit8(0x0F); code.emit8(0x87); size_t jLkBad2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2408ULL);
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x54); code.emit8(0xFB); code.emit8(static_cast<uint8_t>(-8)); // rdx = base + (h-1)*8
    size_t jLkSpin = code.offset();
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0x87); code.emit8(0x02);                                   // xchg eax, [rdx] (implicit LOCK)
    code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x84); size_t jLkGot = code.offset(); code.emit32(0);
    code.emit8(0xF3); code.emit8(0x90);                                   // pause
    code.emit8(0xEB); code.emit8(static_cast<uint8_t>(static_cast<int8_t>(jLkSpin - (code.offset() + 1))));
    code.patchRel32(jLkGot, code.offset());
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xC3);
    code.patchRel32(jLkBad1, code.offset());
    code.patchRel32(jLkBad2, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xC3);

    stubs.syncMutexUnlock = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x8E); size_t jUlBad1 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xFF); code.emit8(64);
    code.emit8(0x0F); code.emit8(0x87); size_t jUlBad2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2408ULL);
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x54); code.emit8(0xFB); code.emit8(static_cast<uint8_t>(-8));
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x02); code.emit32(0); // release store 0
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xC3);
    code.patchRel32(jUlBad1, code.offset());
    code.patchRel32(jUlBad2, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // httpListenServe(rdi=port) -> non-blocking epoll HTTP/1.1 keep-alive loop
    // Flat fd-indexed idleSlots table (1 byte/fd) + per-request arenaMark/Reset.
    // Stack frame (1600 bytes):
    //   [rsp + 0..1535]    epoll_event events[128] (12 bytes each, packed)
    //   [rsp + 1536..1551] epoll_event ev (12 bytes)
    //   [rsp + 1552..1559] int64_t epfd
    //   [rsp + 1560..1567] uint8_t* idleSlots (65536 bytes via allocBytes)
    //   [rsp + 1568..1575] int64_t eventCount
    //   [rsp + 1576..1583] int64_t eventIdx
    //   [rsp + 1584..1591] int64_t listenFd
    // -------------------------------------------------------------------------
    stubs.httpListenServe = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(1608); // 16-byte aligned (6 pushes=48, +1608=1656, +8 ret=1664)
    // Bind & listen on 127.0.0.1:port
    code.emitRel32Call(stubs.httpListenTcp);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x84); size_t jHsFail = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2078ULL);
    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x23);                 // r12 = listenFd
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xA4); code.emit8(0x24); code.emit32(1584);
    // Set listenFd non-blocking: SYS_fcntl(listenFd, F_SETFL=4, O_NONBLOCK=0x800)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0xBE); code.emit32(4);
    code.emit8(0xBA); code.emit32(0x800);
    code.emit8(0xB8); code.emit32(72); code.emit8(0x0F); code.emit8(0x05);
    // Allocate flat fd-indexed idleSlots[65536] (1 byte/fd, zeroed via mmap/arena)
    code.emit8(0xBF); code.emit32(65536);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x84); code.emit8(0x24); code.emit32(1560);
    // epfd = SYS_epoll_create1(EPOLL_CLOEXEC=0x80000)
    code.emit8(0xBF); code.emit32(0x80000);
    code.emit8(0xB8); code.emit32(291); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jHsFail2 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x84); code.emit8(0x24); code.emit32(1552); // save epfd
    // Register listenFd on epoll: ev = {events=EPOLLIN(1), data.fd=listenFd}
    code.emit8(0xC7); code.emit8(0x84); code.emit8(0x24); code.emit32(1536); code.emit32(1);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xA4); code.emit8(0x24); code.emit32(1540);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0xBC); code.emit8(0x24); code.emit32(1552); // rdi = epfd
    code.emit8(0xBE); code.emit32(1);                                     // EPOLL_CTL_ADD
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE2);                 // rdx = listenFd
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x94); code.emit8(0x24); code.emit32(1536); // r10 = &ev
    code.emit8(0xB8); code.emit32(233); code.emit8(0x0F); code.emit8(0x05); // SYS_epoll_ctl

    // Outer epoll_wait loop
    size_t jEpWaitLoop = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0xBC); code.emit8(0x24); code.emit32(1552); // rdi = epfd
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);                 // rsi = events
    code.emit8(0xBA); code.emit32(128);                                   // maxevents = 128
    code.emit8(0x41); code.emit8(0xBA); code.emit32(100);                 // timeout = 100ms
    code.emit8(0xB8); code.emit32(232); code.emit8(0x0F); code.emit8(0x05); // SYS_epoll_wait
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x8E); size_t jEpWaitRetry = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0x84); code.emit8(0x24); code.emit32(1568); // eventCount = rax
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x84); code.emit8(0x24); code.emit32(1576); code.emit32(0); // eventIdx = 0

    // Inner event iteration loop
    size_t jEvLoop = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24); code.emit32(1576); // rax = eventIdx
    code.emit8(0x48); code.emit8(0x3B); code.emit8(0x84); code.emit8(0x24); code.emit32(1568); // cmp eventIdx, eventCount
    code.emit8(0x0F); code.emit8(0x83); size_t jEvDone = code.offset(); code.emit32(0);
    // rcx = events + eventIdx * 12
    code.emit8(0x48); code.emit8(0x6B); code.emit8(0xC8); code.emit8(12);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x0C); code.emit8(0x0C); // rcx = &events[i]
    code.emit8(0x44); code.emit8(0x8B); code.emit8(0x21);                 // r12d = ev.events
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x69); code.emit8(4);  // r13 = ev.data.fd
    // Compare fd == listenFd
    code.emit8(0x4C); code.emit8(0x3B); code.emit8(0xAC); code.emit8(0x24); code.emit32(1584);
    code.emit8(0x0F); code.emit8(0x85); size_t jClientEvent = code.offset(); code.emit32(0);

    // Accept burst loop: accept4(listenFd, 0, 0, SOCK_NONBLOCK|SOCK_CLOEXEC)
    size_t jAccLoop = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0xBC); code.emit8(0x24); code.emit32(1584); // rdi = listenFd
    code.emit8(0x31); code.emit8(0xF6);
    code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0x41); code.emit8(0xBA); code.emit32(0x80800);             // SOCK_NONBLOCK | SOCK_CLOEXEC
    code.emit8(0xB8); code.emit32(288); code.emit8(0x0F); code.emit8(0x05); // SYS_accept4
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jEvNextFromAcc = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);                 // r13 = clientFd
    // Guard clientFd < 65536
    code.emit8(0x49); code.emit8(0x81); code.emit8(0xFD); code.emit32(65536);
    code.emit8(0x0F); code.emit8(0x83); size_t jAccCloseOnly = code.offset(); code.emit32(0);
    // Mark idleSlots[clientFd] = 1
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x9C); code.emit8(0x24); code.emit32(1560);
    code.emit8(0x42); code.emit8(0xC6); code.emit8(0x04); code.emit8(0x2B); code.emit8(1);
    // epoll_ctl(epfd, ADD, clientFd, {EPOLLIN|EPOLLRDHUP, clientFd})
    code.emit8(0xC7); code.emit8(0x84); code.emit8(0x24); code.emit32(1536); code.emit32(0x2001); // EPOLLIN | EPOLLRDHUP
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xAC); code.emit8(0x24); code.emit32(1540);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0xBC); code.emit8(0x24); code.emit32(1552);
    code.emit8(0xBE); code.emit32(1);                                     // EPOLL_CTL_ADD
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEA);
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x94); code.emit8(0x24); code.emit32(1536);
    code.emit8(0xB8); code.emit32(233); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x89); size_t jAccLoopCont = code.offset(); code.emit32(0);
    // If epoll_ctl failed, clear slot and close
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x9C); code.emit8(0x24); code.emit32(1560);
    code.emit8(0x42); code.emit8(0xC6); code.emit8(0x04); code.emit8(0x2B); code.emit8(0);
    code.patchRel32(jAccCloseOnly, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jAccLoopCont, code.offset());
    code.emit8(0xE9); size_t jAccBack = code.offset(); code.emit32(0);
    code.patchRel32(jAccBack, jAccLoop);

    // Client socket event handler (r12d = events, r13 = clientFd)
    code.patchRel32(jClientEvent, code.offset());
    // Save arena mark for O(1) constant-RAM per-request reset (idle sockets hold 0 buffer bytes)
    code.emitRel32Call(stubs.arenaMark);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6);                 // r14 = arenaMark
    // Allocate 16384 + 16 transient request buffer
    code.emit8(0xBF); code.emit32(16384 + 16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7);                 // r15 = rawBuf StrObj*
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x70); code.emit8(16);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x37);                 // rawBuf->ptr = buf
    // n = SYS_read(clientFd, buf, 16384)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xBA); code.emit32(16384);
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0x0F); code.emit8(0x05);
    // If n == -EAGAIN (-11): reset arena and keep armed!
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xF8); code.emit8(static_cast<uint8_t>(-11));
    code.emit8(0x0F); code.emit8(0x84); size_t jHsKeepIdle = code.offset(); code.emit32(0);
    // If n <= 0 (EOF or error): delete from epoll, clear idleSlots, close, reset arena
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x8E); size_t jHsClose = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x47); code.emit8(8);  // rawBuf->len = n
    // req = parseRequest(rawBuf); res = dispatch(req)
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xFF);
    code.emitRel32Call(stubs.httpParseRequest);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emitRel32Call(stubs.httpRouteDispatch);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC3);                 // rbx = resMap
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xDB);
    code.emit8(0x0F); code.emit8(0x84); size_t jHs404 = code.offset(); code.emit32(0);
    // Extract body = resMap["body"]
    emitHeapConstStr("body", 4);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xDF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
    code.emit8(0xBA); code.emit32(1);
    code.emitRel32Call(stubs.mapGet);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7);                 // r15 = body StrObj*
    // Write HTTP/1.1 200 OK header prefix
    emitHeapConstStr("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: ", 64);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x30);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(8);
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05);
    // Write Content-Length decimal
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x7F); code.emit8(8);
    code.emitRel32Call(stubs.intToStr);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x30);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(8);
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05);
    // Write "\r\nConnection: keep-alive\r\n\r\n"
    emitHeapConstStr("\r\nConnection: keep-alive\r\n\r\n", 28);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x30);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(8);
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05);
    // Write body bytes
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x37);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x57); code.emit8(8);
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0xE9); size_t jHsAfterSend = code.offset(); code.emit32(0);
    // 404 Not Found path (keep-alive)
    code.patchRel32(jHs404, code.offset());
    emitHeapConstStr("HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\nConnection: keep-alive\r\n\r\nNot Found", 78);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x30);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(8);
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jHsAfterSend, code.offset());
    // If peer hung up (EPOLLRDHUP/EPOLLHUP/EPOLLERR = 0x2018), close; else keep idle!
    code.emit8(0x41); code.emit8(0xF7); code.emit8(0xC4); code.emit32(0x2018);
    code.emit8(0x0F); code.emit8(0x84); size_t jHsKeepAfterSend = code.offset(); code.emit32(0);

    // Close path: epoll_ctl DEL, idleSlots[fd] = 0, close(fd)
    code.patchRel32(jHsClose, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEA);                 // rdx = clientFd
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0xBC); code.emit8(0x24); code.emit32(1552);
    code.emit8(0xBE); code.emit32(2);                                     // EPOLL_CTL_DEL
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xD2);                 // r10 = 0
    code.emit8(0xB8); code.emit32(233); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x9C); code.emit8(0x24); code.emit32(1560);
    code.emit8(0x42); code.emit8(0xC6); code.emit8(0x04); code.emit8(0x2B); code.emit8(0);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);

    // Reset arena back to mark! (idle sockets keep ZERO request buffer bytes)
    code.patchRel32(jHsKeepIdle, code.offset());
    code.patchRel32(jHsKeepAfterSend, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7);
    code.emitRel32Call(stubs.arenaReset);

    // Next event
    code.patchRel32(jEvNextFromAcc, code.offset());
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0x84); code.emit8(0x24); code.emit32(1576); // eventIdx++
    code.emit8(0xE9); size_t jEvBack = code.offset(); code.emit32(0);
    code.patchRel32(jEvBack, jEvLoop);

    code.patchRel32(jEvDone, code.offset());
    code.patchRel32(jEpWaitRetry, code.offset());
    code.emit8(0xE9); size_t jEpBack = code.offset(); code.emit32(0);
    code.patchRel32(jEpBack, jEpWaitLoop);

    code.patchRel32(jHsFail, code.offset());
    code.patchRel32(jHsFail2, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(1608);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // cryptoRandomBytes(rdi=len) -> rax=StrObj* (SYS_getrandom=318)
    // -------------------------------------------------------------------------
    stubs.cryptoRandomBytes = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC);                 // r12 = len
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x8F); size_t jRbPos = code.offset(); code.emit32(0);
    code.emit8(0x45); code.emit8(0x31); code.emit8(0xE4);                 // clamp <= 0 to 0
    code.patchRel32(jRbPos, code.offset());
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x7C); code.emit8(0x24); code.emit8(16); // rdi = len + 16
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);                 // r13 = StrObj*
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x78); code.emit8(16); // rdi = buf
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x7D); code.emit8(0);  // out->ptr = buf
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x65); code.emit8(8);  // out->len = len
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE6);                 // rsi = len
    code.emit8(0x31); code.emit8(0xD2);                                   // flags = 0
    code.emit8(0xB8); code.emit32(318); code.emit8(0x0F); code.emit8(0x05); // SYS_getrandom
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);                 // return out
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // sync atomics (BSS: 0x2610 = nextHandle, 0x2618 = 64 x int64_t words)
    // -------------------------------------------------------------------------
    stubs.syncAtomicCreate = code.offset();
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xFA);                 // rdx = init
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2610ULL);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0xF0); code.emit8(0x49); code.emit8(0x0F); code.emit8(0xC1); code.emit8(0x03); // lock xadd [r11], rax
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);                 // rax = h (1..64)
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xF8); code.emit8(64);
    code.emit8(0x0F); code.emit8(0x87); size_t jAcBad = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBA); code.emit64(kElfBssAddr + 0x2618ULL);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x54); code.emit8(0xC2); code.emit8(static_cast<uint8_t>(-8)); // [r10 + h*8 - 8] = init
    code.emit8(0xC3);
    code.patchRel32(jAcBad, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    stubs.syncAtomicAdd = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x8E); size_t jAaBad1 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xFF); code.emit8(64);
    code.emit8(0x0F); code.emit8(0x87); size_t jAaBad2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBA); code.emit64(kElfBssAddr + 0x2618ULL);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xF0);                 // rax = delta
    code.emit8(0xF0); code.emit8(0x49); code.emit8(0x0F); code.emit8(0xC1); code.emit8(0x44); code.emit8(0xFA); code.emit8(static_cast<uint8_t>(-8)); // lock xadd [r10+rdi*8-8], rax
    code.emit8(0x48); code.emit8(0x01); code.emit8(0xF0);                 // return old + delta
    code.emit8(0xC3);
    code.patchRel32(jAaBad1, code.offset());
    code.patchRel32(jAaBad2, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    stubs.syncAtomicGet = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x8E); size_t jAgBad1 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xFF); code.emit8(64);
    code.emit8(0x0F); code.emit8(0x87); size_t jAgBad2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBA); code.emit64(kElfBssAddr + 0x2618ULL);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0xFA); code.emit8(static_cast<uint8_t>(-8));
    code.emit8(0xC3);
    code.patchRel32(jAgBad1, code.offset());
    code.patchRel32(jAgBad2, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    stubs.syncAtomicSet = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x8E); size_t jAsBad1 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xFF); code.emit8(64);
    code.emit8(0x0F); code.emit8(0x87); size_t jAsBad2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBA); code.emit64(kElfBssAddr + 0x2618ULL);
    code.emit8(0x49); code.emit8(0x87); code.emit8(0x74); code.emit8(0xFA); code.emit8(static_cast<uint8_t>(-8)); // xchg (seq_cst store)
    code.emit8(0xB8); code.emit32(1); code.emit8(0xC3);
    code.patchRel32(jAsBad1, code.offset());
    code.patchRel32(jAsBad2, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    stubs.syncAtomicCas = code.offset();
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
    code.emit8(0x0F); code.emit8(0x8E); size_t jCasBad1 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xFF); code.emit8(64);
    code.emit8(0x0F); code.emit8(0x87); size_t jCasBad2 = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBA); code.emit64(kElfBssAddr + 0x2618ULL);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xF0);                 // rax = expected
    code.emit8(0xF0); code.emit8(0x49); code.emit8(0x0F); code.emit8(0xB1); code.emit8(0x54); code.emit8(0xFA); code.emit8(static_cast<uint8_t>(-8)); // lock cmpxchg [r10+rdi*8-8], rdx
    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
    code.emit8(0xC3);
    code.patchRel32(jCasBad1, code.offset());
    code.patchRel32(jCasBad2, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // sysCwd() -> rax=StrObj* (SYS_getcwd=79)
    // -------------------------------------------------------------------------
    stubs.sysCwd = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54);
    code.emit8(0xBF); code.emit32(4096 + 16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4);                 // r12 = StrObj*
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x78); code.emit8(16); // rdi = buf
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x3C); code.emit8(0x24); // out->ptr = buf
    code.emit8(0xBE); code.emit32(4096);
    code.emit8(0xB8); code.emit32(79); code.emit8(0x0F); code.emit8(0x05); // SYS_getcwd
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x8E); size_t jCwdBad = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC8);                 // strip trailing NUL
    code.emit8(0xE9); size_t jCwdOk = code.offset(); code.emit32(0);
    code.patchRel32(jCwdBad, code.offset());
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jCwdOk, code.offset());
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);
    code.emit8(0x41); code.emit8(0x5C); code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // sysMkdir(rdi=path) -> rax=1/0 (SYS_mkdir=83, mode 0755)
    // -------------------------------------------------------------------------
    stubs.sysMkdir = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emitRel32Call(stubs.toCStr);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
    code.emit8(0xBE); code.emit32(0755);
    code.emit8(0xB8); code.emit32(83); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
    code.emit8(0x5D); code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // stdlib net: TCP sockets (loopback 127.0.0.1 IPv4)
    // -------------------------------------------------------------------------
    stubs.netTcpListen = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(32);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF4);                 // r12 = port
    code.emit8(0xBF); code.emit32(2); code.emit8(0xBE); code.emit32(1); code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0xB8); code.emit32(41); code.emit8(0x0F); code.emit8(0x05); // SYS_socket
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jNlFail = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);                 // r13 = fd
    code.emit8(0xC7); code.emit8(0x44); code.emit8(0x24); code.emit8(16); code.emit32(1);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xBE); code.emit32(1); code.emit8(0xBA); code.emit32(2);
    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x54); code.emit8(0x24); code.emit8(16);
    code.emit8(0x41); code.emit8(0xB8); code.emit32(4);
    code.emit8(0xB8); code.emit32(54); code.emit8(0x0F); code.emit8(0x05); // SO_REUSEADDR
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x04); code.emit8(0x24); code.emit32(0);
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x44); code.emit8(0x24); code.emit8(8); code.emit32(0);
    code.emit8(0x66); code.emit8(0xC7); code.emit8(0x04); code.emit8(0x24); code.emit8(2); code.emit8(0);
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xE0); code.emit8(0x86); code.emit8(0xC4);
    code.emit8(0x66); code.emit8(0x89); code.emit8(0x44); code.emit8(0x24); code.emit8(2);
    code.emit8(0xC7); code.emit8(0x44); code.emit8(0x24); code.emit8(4); code.emit32(0x0100007Fu);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(16);
    code.emit8(0xB8); code.emit32(49); code.emit8(0x0F); code.emit8(0x05); // SYS_bind
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jNlClose = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xBE); code.emit32(128);
    code.emit8(0xB8); code.emit32(50); code.emit8(0x0F); code.emit8(0x05); // SYS_listen
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jNlClose2 = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0xE9); size_t jNlDone = code.offset(); code.emit32(0);
    code.patchRel32(jNlClose, code.offset());
    code.patchRel32(jNlClose2, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jNlFail, code.offset());
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0xC0); code.emit32(static_cast<uint32_t>(-1));
    code.patchRel32(jNlDone, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(32);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    stubs.netTcpAccept = code.offset();
    code.emit8(0x31); code.emit8(0xF6); code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0x41); code.emit8(0xBA); code.emit32(0x80000); // SOCK_CLOEXEC
    code.emit8(0xB8); code.emit32(288); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0xC3);

    stubs.netTcpConnect = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(16);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF4);                 // r12 = port
    code.emit8(0xBF); code.emit32(2); code.emit8(0xBE); code.emit32(1); code.emit8(0x31); code.emit8(0xD2);
    code.emit8(0xB8); code.emit32(41); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jNcFail = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5);                 // r13 = fd
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x04); code.emit8(0x24); code.emit32(0);
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0x44); code.emit8(0x24); code.emit8(8); code.emit32(0);
    code.emit8(0x66); code.emit8(0xC7); code.emit8(0x04); code.emit8(0x24); code.emit8(2); code.emit8(0);
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xE0); code.emit8(0x86); code.emit8(0xC4);
    code.emit8(0x66); code.emit8(0x89); code.emit8(0x44); code.emit8(0x24); code.emit8(2);
    code.emit8(0xC7); code.emit8(0x44); code.emit8(0x24); code.emit8(4); code.emit32(0x0100007Fu);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(16);
    code.emit8(0xB8); code.emit32(42); code.emit8(0x0F); code.emit8(0x05); // SYS_connect
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jNcClose = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8);
    code.emit8(0xE9); size_t jNcDone = code.offset(); code.emit32(0);
    code.patchRel32(jNcClose, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jNcFail, code.offset());
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0xC0); code.emit32(static_cast<uint32_t>(-1));
    code.patchRel32(jNcDone, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(16);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    stubs.netSend = code.offset();
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x56); code.emit8(8);  // rdx = data->len
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x36);                 // rsi = data->ptr
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05); // SYS_write
    code.emit8(0xC3);

    stubs.netRecv = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC);                 // r12 = fd
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5);                 // r13 = maxBytes
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x7D); code.emit8(16); // rdi = maxBytes + 16
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6);                 // r14 = StrObj*
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x70); code.emit8(16); // rsi = buf
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x36);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);                 // rdi = fd
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEA);                 // rdx = maxBytes
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0x0F); code.emit8(0x05); // SYS_read
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x89); size_t jNrOk = code.offset(); code.emit32(0);
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jNrOk, code.offset());
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x46); code.emit8(8);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF0);
    code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    stubs.netClose = code.offset();
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05); // SYS_close
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
    code.emit8(0xC3);

    // -------------------------------------------------------------------------
    // stdlib websocket (RFC 6455 server & client on top of net TCP)
    // BSS: 0x2820 = wsLastOpcode[1024] (int64_t per fd)
    // -------------------------------------------------------------------------
    // wsSendFrame(rdi=fd, rsi=data(StrObj*), rdx=opcode) -> rax=bytesSent
    stubs.wsSendFrame = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55); code.emit8(0x41); code.emit8(0x56);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(16);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC);                 // r12 = fd
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x2E);                 // r13 = [rsi] (data->ptr)
    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x76); code.emit8(8);  // r14 = [rsi+8] (data->len)
    // Header byte 0: FIN (0x80) | (opcode & 0x0F)
    code.emit8(0x83); code.emit8(0xE2); code.emit8(0x0F);
    code.emit8(0x81); code.emit8(0xCA); code.emit32(0x80);
    code.emit8(0x88); code.emit8(0x14); code.emit8(0x24);                 // [rsp+0] = b0
    // If len < 126: 2-byte header; else 4-byte extended 16-bit header
    code.emit8(0x49); code.emit8(0x83); code.emit8(0xFE); code.emit8(126);
    code.emit8(0x0F); code.emit8(0x83); size_t jWsExt = code.offset(); code.emit32(0);
    code.emit8(0x44); code.emit8(0x88); code.emit8(0x74); code.emit8(0x24); code.emit8(1); // [rsp+1] = len
    code.emit8(0xBA); code.emit32(2);
    code.emit8(0xE9); size_t jWsHdrGo = code.offset(); code.emit32(0);
    code.patchRel32(jWsExt, code.offset());
    code.emit8(0xC6); code.emit8(0x44); code.emit8(0x24); code.emit8(1); code.emit8(126);
    code.emit8(0x44); code.emit8(0x89); code.emit8(0xF0);
    code.emit8(0xC1); code.emit8(0xE8); code.emit8(8);
    code.emit8(0x88); code.emit8(0x44); code.emit8(0x24); code.emit8(2);  // high byte
    code.emit8(0x44); code.emit8(0x88); code.emit8(0x74); code.emit8(0x24); code.emit8(3); // low byte
    code.emit8(0xBA); code.emit32(4);
    code.patchRel32(jWsHdrGo, code.offset());
    // Write header
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05);
    // Write payload bytes
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEE);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF2);
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(16);
    code.emit8(0x41); code.emit8(0x5E); code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // wsRecvFrame(rdi=fd, rsi=maxBytes) -> rax=StrObj*
    stubs.wsRecvFrame = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x41); code.emit8(0x56); code.emit8(0x41); code.emit8(0x57);
    code.emit8(0x53);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(24);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFC);                 // r12 = fd
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xF5);                 // r13 = maxBytes
    // Read 2-byte header into [rsp+0..1]
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(2);
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xF8); code.emit8(2);
    code.emit8(0x0F); code.emit8(0x8C); size_t jWrEmpty = code.offset(); code.emit32(0);
    // Record opcode = b0 & 0x0F into wsLastOpcode[fd]
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x24);
    code.emit8(0x83); code.emit8(0xE0); code.emit8(0x0F);
    code.emit8(0x49); code.emit8(0x81); code.emit8(0xFC); code.emit32(1024);
    code.emit8(0x0F); code.emit8(0x83); size_t jWrNoOp = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2820ULL);
    code.emit8(0x4B); code.emit8(0x89); code.emit8(0x04); code.emit8(0xE3); // [r11 + r12*8] = opcode
    code.patchRel32(jWrNoOp, code.offset());
    // Decode b1: rbx = masked (0/1), r14 = payloadLen
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x44); code.emit8(0x24); code.emit8(1);
    code.emit8(0x89); code.emit8(0xC3);
    code.emit8(0xC1); code.emit8(0xEB); code.emit8(7);                    // ebx = masked bit
    code.emit8(0x83); code.emit8(0xE0); code.emit8(0x7F);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6);                 // r14 = len7
    code.emit8(0x49); code.emit8(0x83); code.emit8(0xFE); code.emit8(126);
    code.emit8(0x0F); code.emit8(0x85); size_t jWrNo16 = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x74); code.emit8(0x24); code.emit8(8);
    code.emit8(0xBA); code.emit32(2);
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
    code.emit8(0xC1); code.emit8(0xE0); code.emit8(8);
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x4C); code.emit8(0x24); code.emit8(9);
    code.emit8(0x09); code.emit8(0xC8);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6);                 // r14 = ext16 len
    code.patchRel32(jWrNo16, code.offset());
    // If masked, read 4-byte mask into [rsp+16..19]
    code.emit8(0x85); code.emit8(0xDB);
    code.emit8(0x0F); code.emit8(0x84); size_t jWrNoMask = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x74); code.emit8(0x24); code.emit8(16);
    code.emit8(0xBA); code.emit32(4);
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jWrNoMask, code.offset());
    // Clamp payloadLen to maxBytes
    code.emit8(0x4D); code.emit8(0x39); code.emit8(0xEE);
    code.emit8(0x0F); code.emit8(0x86); size_t jWrLenOk = code.offset(); code.emit32(0);
    code.emit8(0x4D); code.emit8(0x89); code.emit8(0xEE);
    code.patchRel32(jWrLenOk, code.offset());
    // Alloc StrObj*(r14 + 16)
    code.emit8(0x49); code.emit8(0x8D); code.emit8(0x7E); code.emit8(16);
    code.emitRel32Call(stubs.allocBytes);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC7);                 // r15 = StrObj*
    code.emit8(0x48); code.emit8(0x8D); code.emit8(0x70); code.emit8(16);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x37);                 // str->ptr = buf
    // Read payload bytes
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF2);
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x89); size_t jWrReadOk = code.offset(); code.emit32(0);
    code.emit8(0x31); code.emit8(0xC0);
    code.patchRel32(jWrReadOk, code.offset());
    code.emit8(0x49); code.emit8(0x89); code.emit8(0x47); code.emit8(8);  // str->len = got
    // Unmask if masked
    code.emit8(0x85); code.emit8(0xDB);
    code.emit8(0x0F); code.emit8(0x84); size_t jWrDone = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x37);                 // rsi = buf
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x4F); code.emit8(8);  // rcx = len
    code.emit8(0x31); code.emit8(0xD2);                                   // rdx = i = 0
    size_t jWrUnm = code.offset();
    code.emit8(0x48); code.emit8(0x39); code.emit8(0xCA);
    code.emit8(0x0F); code.emit8(0x83); size_t jWrDone2 = code.offset(); code.emit32(0);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xD0);
    code.emit8(0x83); code.emit8(0xE0); code.emit8(3);                    // eax = i & 3
    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x44); code.emit8(0x04); code.emit8(16); // mask[i&3]
    code.emit8(0x30); code.emit8(0x04); code.emit8(0x16);                 // buf[i] ^= mask
    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC2);
    code.emit8(0xE9); size_t jWrUnmB = code.offset(); code.emit32(0);
    code.patchRel32(jWrUnmB, jWrUnm);
    code.patchRel32(jWrDone, code.offset());
    code.patchRel32(jWrDone2, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF8);
    code.emit8(0xE9); size_t jWrRet = code.offset(); code.emit32(0);
    code.patchRel32(jWrEmpty, code.offset());
    emitHeapConstStr("", 0);
    code.patchRel32(jWrRet, code.offset());
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(24);
    code.emit8(0x5B);
    code.emit8(0x41); code.emit8(0x5F); code.emit8(0x41); code.emit8(0x5E);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // wsCloseFrame(rdi=fd, rsi=code, rdx=reason) -> rax=1
    stubs.wsCloseFrame = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(16);
    code.emit8(0xC6); code.emit8(0x04); code.emit8(0x24); code.emit8(0x88); // FIN | CLOSE
    code.emit8(0xC6); code.emit8(0x44); code.emit8(0x24); code.emit8(1); code.emit8(0);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(2);
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0xB8); code.emit32(1);
    code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(16);
    code.emit8(0x5D); code.emit8(0xC3);

    // wsLastOpcode(rdi=fd) -> rax=opcode
    stubs.wsLastOpcode = code.offset();
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xFF); code.emit32(1024);
    code.emit8(0x0F); code.emit8(0x83); size_t jWoBad = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2820ULL);
    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x04); code.emit8(0xFB);
    code.emit8(0xC3);
    code.patchRel32(jWoBad, code.offset());
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0xC3);

    // wsAccept(rdi=listenFd) -> rax=clientFd (accept + HTTP Upgrade -> 101)
    stubs.wsAccept = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(2048);
    code.emitRel32Call(stubs.netTcpAccept);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jWaFail = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4);                 // r12 = clientFd
    // Read HTTP Upgrade request
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(2048);
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x8E); size_t jWaClose = code.offset(); code.emit32(0);
    // Send HTTP/1.1 101 Switching Protocols response
    emitHeapConstStr("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n", 129);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x30);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(8);
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);
    code.emit8(0xE9); size_t jWaDone = code.offset(); code.emit32(0);
    code.patchRel32(jWaClose, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jWaFail, code.offset());
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0xC0); code.emit32(static_cast<uint32_t>(-1));
    code.patchRel32(jWaDone, code.offset());
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(2048);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);

    // wsConnect(rdi=host, rsi=port, rdx=path) -> rax=clientFd
    stubs.wsConnect = code.offset();
    code.emit8(0x55); code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
    code.emit8(0x41); code.emit8(0x54); code.emit8(0x41); code.emit8(0x55);
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(2048);
    code.emitRel32Call(stubs.netTcpConnect);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x88); size_t jWcFail = code.offset(); code.emit32(0);
    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4);                 // r12 = fd
    emitHeapConstStr("GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n", 145);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x30);
    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(8);
    code.emit8(0xB8); code.emit32(1); code.emit8(0x0F); code.emit8(0x05);
    // Read 101 response
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
    code.emit8(0xBA); code.emit32(2048);
    code.emit8(0x31); code.emit8(0xC0); code.emit8(0x0F); code.emit8(0x05);
    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
    code.emit8(0x0F); code.emit8(0x8E); size_t jWcClose = code.offset(); code.emit32(0);
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE0);
    code.emit8(0xE9); size_t jWcDone = code.offset(); code.emit32(0);
    code.patchRel32(jWcClose, code.offset());
    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7);
    code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05);
    code.patchRel32(jWcFail, code.offset());
    code.emit8(0x48); code.emit8(0xC7); code.emit8(0xC0); code.emit32(static_cast<uint32_t>(-1));
    code.patchRel32(jWcDone, code.offset());
    code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(2048);
    code.emit8(0x41); code.emit8(0x5D); code.emit8(0x41); code.emit8(0x5C);
    code.emit8(0x5D); code.emit8(0xC3);
#include "aot_elf_ext.inc"
#include "aot_elf_p2.inc"
#include "aot_elf_fault.inc"
    return stubs;
}

bool writeBundledExecutable(const std::string& selfExePath,
                            const std::string& payloadSource,
                            const std::string& outputPath,
                            std::string& errorOut) {
    int inFd = ::open(selfExePath.c_str(), O_RDONLY | O_CLOEXEC);
    if (inFd < 0) {
        errorOut = "Failed to open Nevaarize executable for bundling: " + selfExePath;
        return false;
    }
    struct stat st {};
    if (::fstat(inFd, &st) != 0 || st.st_size <= 0) {
        ::close(inFd);
        errorOut = "Failed to stat Nevaarize executable";
        return false;
    }
    std::string tmp = outputPath + ".nva.tmp";
    int outFd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
    if (outFd < 0) {
        ::close(inFd);
        errorOut = "Failed to open output file for writing: " + outputPath;
        return false;
    }
    uint8_t chunk[65536];
    bool ok = true;
    while (true) {
        ssize_t got = ::read(inFd, chunk, sizeof(chunk));
        if (got == 0) break;
        if (got < 0) { ok = false; break; }
        if (!writeAllFd(outFd, chunk, static_cast<size_t>(got))) { ok = false; break; }
    }
    ::close(inFd);
    if (ok && !payloadSource.empty()) {
        ok = writeAllFd(outFd, payloadSource.data(), payloadSource.size());
    }
    if (ok) {
        uint64_t sz = static_cast<uint64_t>(payloadSource.size());
        uint64_t hash = fnv1a64(payloadSource.data(), payloadSource.size());
        uint8_t footer[kBundleFooterSize];
        std::memcpy(footer, &sz, 8);
        std::memcpy(footer + 8, &hash, 8);
        std::memcpy(footer + 16, kBundleMagic, 8);
        ok = writeAllFd(outFd, footer, kBundleFooterSize);
    }
    if (::close(outFd) != 0) ok = false;
    if (!ok) {
        ::unlink(tmp.c_str());
        errorOut = "Failed while writing standalone bundled binary: " + outputPath;
        return false;
    }
    if (::chmod(tmp.c_str(), 0755) != 0 || ::rename(tmp.c_str(), outputPath.c_str()) != 0) {
        ::unlink(tmp.c_str());
        errorOut = "Failed to finalize standalone binary: " + outputPath;
        return false;
    }
    return true;
}

bool tryReadEmbeddedPayload(const char* argv0, std::string& payloadOut) {
    int fd = ::open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
    if (fd < 0 && argv0) fd = ::open(argv0, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st {};
    if (::fstat(fd, &st) != 0 || static_cast<uint64_t>(st.st_size) < kBundleFooterSize) {
        ::close(fd);
        return false;
    }
    off_t footerOff = st.st_size - static_cast<off_t>(kBundleFooterSize);
    if (::lseek(fd, footerOff, SEEK_SET) != footerOff) {
        ::close(fd);
        return false;
    }
    uint8_t footer[kBundleFooterSize];
    if (::read(fd, footer, kBundleFooterSize) != static_cast<ssize_t>(kBundleFooterSize)) {
        ::close(fd);
        return false;
    }
    if (std::memcmp(footer + 16, kBundleMagic, 8) != 0) {
        ::close(fd);
        return false;
    }
    uint64_t payloadSize = 0;
    uint64_t expectedHash = 0;
    std::memcpy(&payloadSize, footer, 8);
    std::memcpy(&expectedHash, footer + 8, 8);
    if (payloadSize == 0 || payloadSize > static_cast<uint64_t>(footerOff) || payloadSize > (64ULL * 1024ULL * 1024ULL)) {
        ::close(fd);
        return false;
    }
    off_t payloadOff = footerOff - static_cast<off_t>(payloadSize);
    if (::lseek(fd, payloadOff, SEEK_SET) != payloadOff) {
        ::close(fd);
        return false;
    }
    std::string payload(static_cast<size_t>(payloadSize), '\0');
    size_t got = 0;
    while (got < payloadSize) {
        ssize_t n = ::read(fd, payload.data() + got, static_cast<size_t>(payloadSize) - got);
        if (n <= 0) {
            ::close(fd);
            return false;
        }
        got += static_cast<size_t>(n);
    }
    ::close(fd);
    if (fnv1a64(payload.data(), payload.size()) != expectedHash) {
        return false;
    }
    payloadOut = std::move(payload);
    return true;
}

} // namespace aot
} // namespace nevaarize
