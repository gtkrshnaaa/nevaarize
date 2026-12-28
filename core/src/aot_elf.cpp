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
    appendU16(img, 1); // e_phnum (single PT_LOAD PF_R|PF_X)
    appendU16(img, 0);
    appendU16(img, 0);
    appendU16(img, 0);

    size_t totalSize = static_cast<size_t>(kElfCodeOffset) + code.size() + rodata.size();

    // PT_LOAD program header (56 bytes)
    appendU32(img, 1); // PT_LOAD
    appendU32(img, 5); // PF_R | PF_X
    appendU64(img, 0); // p_offset
    appendU64(img, kElfBaseAddr); // p_vaddr
    appendU64(img, kElfBaseAddr); // p_paddr
    appendU64(img, totalSize); // p_filesz
    appendU64(img, totalSize); // p_memsz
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
