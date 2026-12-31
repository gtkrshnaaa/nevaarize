/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * aot_elf.hpp - Zero-dependency Linux x86-64 static ELF64 writer and
 * standalone bundle footer helpers for `nevaarize build`.
 */

#ifndef NEVAARIZE_AOT_ELF_HPP
#define NEVAARIZE_AOT_ELF_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace nevaarize {
namespace aot {

constexpr uint64_t kElfBaseAddr = 0x400000ULL;
constexpr uint64_t kElfHeaderSize = 64ULL;
constexpr uint64_t kElfPhdrSize = 56ULL;
constexpr uint64_t kElfCodeOffset = 0x1000ULL; // page-aligned code start
constexpr uint64_t kElfBssAddr = 0x600000ULL;    // 4 KB RW BSS: [0..15] heapCur/End, [16..4095] globals

class CodeEmit {
public:
    void emit8(uint8_t b) { bytes_.push_back(b); }
    void emit32(uint32_t v) {
        bytes_.push_back(static_cast<uint8_t>(v & 0xFFu));
        bytes_.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        bytes_.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
        bytes_.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    }
    void emit64(uint64_t v) {
        emit32(static_cast<uint32_t>(v & 0xFFFFFFFFu));
        emit32(static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFu));
    }
    void emitBytes(const void* data, size_t len) {
        const auto* p = static_cast<const uint8_t*>(data);
        bytes_.insert(bytes_.end(), p, p + len);
    }
    size_t offset() const { return bytes_.size(); }
    void patch8(size_t off, uint8_t v) { bytes_[off] = v; }
    void patch32(size_t off, uint32_t v) {
        bytes_[off] = static_cast<uint8_t>(v & 0xFFu);
        bytes_[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        bytes_[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        bytes_[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    }
    void patch64(size_t off, uint64_t v) {
        patch32(off, static_cast<uint32_t>(v & 0xFFFFFFFFu));
        patch32(off + 4, static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFu));
    }
    void emitRel32Call(size_t targetOff) {
        emit8(0xE8);
        int64_t rel = static_cast<int64_t>(targetOff) - static_cast<int64_t>(offset() + 4);
        emit32(static_cast<uint32_t>(static_cast<int32_t>(rel)));
    }
    size_t emitCallPlaceholder() {
        emit8(0xE8);
        size_t p = offset();
        emit32(0);
        return p;
    }
    void patchRel32(size_t patchOff, size_t targetOff) {
        int64_t rel = static_cast<int64_t>(targetOff) - static_cast<int64_t>(patchOff + 4);
        patch32(patchOff, static_cast<uint32_t>(static_cast<int32_t>(rel)));
    }
    void alignTo(size_t align, uint8_t fill = 0x90) {
        while ((bytes_.size() % align) != 0) bytes_.push_back(fill);
    }
    const std::vector<uint8_t>& data() const { return bytes_; }

private:
    std::vector<uint8_t> bytes_;
};

// Emit a complete static Linux x86-64 ET_EXEC ELF64 binary with one RX PT_LOAD
// segment covering headers + code + rodata, and write it atomically with mode 0755.
bool writeStaticElf64(const std::string& outputPath,
                      const std::vector<uint8_t>& code,
                      const std::vector<uint8_t>& rodata,
                      size_t entryOffsetInCode,
                      size_t& outRodataVaddr,
                      std::string& errorOut);

// Build final ELF64 bytes using a pre-known rodata vaddr (page-aligned after code).
bool writeStaticElf64Image(const std::string& outputPath,
                           const std::vector<uint8_t>& code,
                           const std::vector<uint8_t>& rodata,
                           size_t entryOffsetInCode,
                           std::string& errorOut);

// Freestanding Tier 1 runtime helper offsets inside CodeEmit.
struct RuntimeStubs {
    size_t writeBytes = 0;    // rdi=ptr, rsi=len
    size_t printInt = 0;      // rdi=int64 (no newline)
    size_t printFloat = 0;    // xmm0=double (no newline)
    size_t printNewline = 0;  // no args
    size_t printSpace = 0;    // no args
    size_t exitZero = 0;      // no args
    size_t allocBytes = 0;    // rdi=size -> rax=ptr (16-byte aligned, SYS_mmap bump)
    size_t ptrAlloc = 0;      // no args -> rax=16B cell from freelist or allocBytes
    size_t ptrFree = 0;       // rdi=cell -> push onto userspace freelist (O(1), zero syscall)
    size_t printStr = 0;      // rdi=StrObj* {ptr, len}
    size_t strConcat = 0;     // rdi=StrObj* a, rsi=StrObj* b -> rax=StrObj*
    size_t strEq = 0;         // rdi=StrObj* a, rsi=StrObj* b -> rax=0/1
    size_t strCharAt = 0;     // rdi=StrObj* s, rsi=idx -> rax=StrObj*
    size_t arrAlloc = 0;      // rdi=len -> rax=ArrObj* {len, cap, dataPtr}
    size_t arrPush = 0;       // rdi=ArrObj*, rsi=val -> rax=ArrObj*
    size_t printArr = 0;      // rdi=ArrObj*, rsi=elemKind (0=int, 1=float, 2=str)
    size_t mapAlloc = 0;      // no args -> rax=MapObj* {len, cap, entriesPtr}
    size_t mapSet = 0;        // rdi=MapObj*, rsi=key, rdx=val, rcx=isStrKey
    size_t mapGet = 0;        // rdi=MapObj*, rsi=key, rdx=isStrKey -> rax=val
    size_t timeNowNs = 0;     // no args -> rax=monotonic nanos (SYS_clock_gettime)
    size_t timeSleepMs = 0;   // rdi=ms (SYS_nanosleep)
    size_t strSubstr = 0;     // rdi=StrObj*, rsi=start, rdx=end -> rax=StrObj*
    size_t strCharCodeAt = 0; // rdi=StrObj*, rsi=idx -> rax=byte (or -1)
    size_t strIndexOf = 0;    // rdi=StrObj* hay, rsi=StrObj* needle -> rax=idx (or -1)
    size_t strToCase = 0;     // rdi=StrObj*, rsi=0(lower)|1(upper) -> rax=StrObj*
    size_t strEndsWith = 0;   // rdi=StrObj* s, rsi=StrObj* suf -> rax=0/1
    size_t strStartsWith = 0; // rdi=StrObj* s, rsi=StrObj* pre -> rax=0/1
    size_t strTrim = 0;       // rdi=StrObj* -> rax=StrObj*
    size_t mapHas = 0;        // rdi=MapObj*, rsi=key, rdx=isStrKey -> rax=0/1
    size_t mapKeys = 0;       // rdi=MapObj* -> rax=ArrObj*
    size_t mapValues = 0;     // rdi=MapObj* -> rax=ArrObj*
    size_t arrRemove = 0;     // rdi=ArrObj*, rsi=idx -> rax=1/0
    size_t intToStr = 0;      // rdi=int64 -> rax=StrObj*
    size_t strReplace = 0;    // rdi=s, rsi=old, rdx=new -> rax=StrObj*
    size_t strReplaceFirst = 0; // rdi=s, rsi=old, rdx=new -> rax=StrObj*
    size_t strReplaceLast = 0;  // rdi=s, rsi=old, rdx=new -> rax=StrObj*
    size_t strSplit = 0;      // rdi=s, rsi=delim -> rax=ArrObj* of StrObj*
    size_t timeFormatUtc = 0; // no args -> rax=StrObj* "YYYY-MM-DD HH:MM:SS"
    size_t strTemplate = 0;   // rdi=tmpl, rsi=MapObj* -> rax=StrObj*
    size_t pathJoin = 0;      // rdi=a, rsi=b -> rax=StrObj*
    size_t pathDirname = 0;   // rdi=p -> rax=StrObj*
    size_t pathBasename = 0;  // rdi=p -> rax=StrObj*
    size_t pathExt = 0;       // rdi=p -> rax=StrObj*
    size_t strFormat = 0;     // rdi=fmt, rsi=ArrObj* (StrObj* elements) -> rax=StrObj*
    size_t toCStr = 0;        // rdi=StrObj* -> rax=nul-terminated char*
    size_t fileWrite = 0;     // rdi=path(StrObj*), rsi=body(StrObj*) -> rax=1/0
    size_t fileRead = 0;      // rdi=path(StrObj*) -> rax=StrObj*
    size_t fileUnlink = 0;    // rdi=path(StrObj*) -> rax=1/0
    size_t fileExists = 0;    // rdi=path(StrObj*) -> rax=1/0 (SYS_access F_OK)
    size_t mathRoot = 0;      // rdi=xs, rsi=ys -> xmm0 (bits in rax)
    size_t mathDft = 0;       // rdi=re, rsi=im, rdx=inverse(0/1) -> rax=MapObj* {"re","im"}
    size_t sysCapture = 0;      // rdi=cmd, rsi=argsArr -> rax=MapObj* {"exitCode","stdout","stderr"}
    size_t sysParseArgs = 0;    // rdi=argsArr -> rax=MapObj* {"positionals","flags"}
    size_t sysArgs = 0;         // -> rax=ArrObj* of StrObj* from argv[1..argc-1]
    size_t sysIsDir = 0;        // rdi=path(StrObj*) -> rax=1/0 via SYS_stat S_IFDIR
    size_t sysListDir = 0;      // rdi=path(StrObj*) -> rax=ArrObj* of StrObj* via SYS_getdents64
    size_t sysParseCommand = 0; // rdi=argsArr, rsi=specsMap -> rax=MapObj*
    size_t sysFormatHelp = 0;   // rdi=appName, rsi=desc, rdx=specsMap -> rax=StrObj*
    size_t printAny = 0;        // rdi=tagged value (bit0=1 => StrObj*|1, else int) -> print
    size_t csvParseString = 0;  // rdi=StrObj* -> rax=ArrObj* of ArrObj* of StrObj*
    size_t jsonParseString = 0; // rdi=StrObj* -> rax=MapObj*/ArrObj*/StrObj*/int64
    size_t jsonStringify = 0;   // rdi=val -> rax=StrObj*
    size_t jsonCompact = 0;     // rdi=StrObj* -> rax=StrObj* (strip WS outside strings)
    size_t cryptoSha256Hex = 0; // rdi=StrObj* -> rax=StrObj* (64 lowercase hex chars)
    size_t aiFill = 0;          // rdi=count, rsi=doubleBits -> rax=ArrObj*
    size_t aiAdd = 0;           // rdi=ArrObj* a, rsi=ArrObj* b (in-place a += b)
    size_t aiSub = 0;           // rdi=ArrObj* a, rsi=ArrObj* b (in-place a -= b)
    size_t aiScale = 0;         // rdi=ArrObj* a, rsi=doubleBits (in-place a *= s)
    size_t aiMean = 0;          // rdi=ArrObj* a -> rax=doubleBits
    size_t aiRelu = 0;          // rdi=ArrObj* a, rsi=alphaBits -> rax=ArrObj*
    size_t aiMse = 0;           // rdi=pred, rsi=target -> rax=doubleBits
    size_t aiL1 = 0;            // rdi=pred, rsi=target -> rax=doubleBits
    size_t aiReduce = 0;        // rdi=a, rsi=0(max)|1(min)|2(argmax)|3(argmin) -> rax=val/idx
    size_t aiOneHot = 0;        // rdi=idx, rsi=size -> rax=ArrObj*
    size_t harnessReadLine = 0; // no args -> rax=StrObj* (SYS_read fd 0 until '\n' or EOF)
    size_t harnessWriteLine = 0;// rdi=StrObj* (SYS_write fd 1 + '\n')
    size_t sysGetEnv = 0;       // rdi=StrObj* name -> rax=StrObj* value (from _start envp)
    size_t jsonMapStringify = 0;// rdi=MapObj* -> rax=StrObj*
    size_t jsonArrStringify = 0;// rdi=ArrObj* -> rax=StrObj*
    size_t floatToStr = 0;      // xmm0=double -> rax=StrObj*
    size_t harnessMetricAdd = 0;    // rdi=name, rsi=delta
    size_t harnessMetricRender = 0; // no args -> rax=StrObj*
    size_t harnessListenUnix = 0;   // rdi=path -> rax=1/0
    size_t harnessAcceptUnix = 0;   // no args -> rax=1/0
    size_t harnessCloseUnix = 0;    // no args -> rax=1
    size_t httpMakeResponse = 0;    // rdi=status, rsi=headers, rdx=body -> rax=MapObj*
    size_t httpMakeStats = 0;       // no args -> rax=MapObj*
    size_t aiRandU = 0;             // rdi=count -> rax=ArrObj* of [0,1) doubles (SYS_getrandom)
    size_t aiSoftmax = 0;           // rdi=ArrObj* -> rax=ArrObj* (stable exp/sum)
    size_t clawCrawlFile = 0;       // rdi=path -> rax=ArrObj* of MapObj* {"tag","text","attrs"}
    size_t clawSelect = 0;          // rdi=ArrObj*, rsi=selector -> rax=ArrObj*
    size_t httpListenTcp = 0;       // rdi=port(0=ephemeral) -> rax=boundPort (AF_INET 127.0.0.1)
    size_t httpStopTcp = 0;         // no args -> rax=1 (SYS_close)
    size_t harnessLogEvent = 0;     // rdi=level, rsi=event, rdx=fieldsMap -> rax=1
    size_t arenaMark = 0;           // no args -> rax=current heap cursor
    size_t arenaReset = 0;          // rdi=mark -> restores cursor if in same slab
    size_t futexWait = 0;           // rdi=addr, rsi=expected -> SYS_futex(FUTEX_WAIT)
    size_t futexWake = 0;           // rdi=addr, rsi=count -> SYS_futex(FUTEX_WAKE)
    size_t threadSpawn = 0;         // rdi=fnPtr, rsi=arg -> rax=tid (SYS_clone)
    size_t httpParseRequest = 0;    // rdi=rawStrObj* -> rax=MapObj* {"method","path","body"}
    size_t httpRouteRegister = 0;   // rdi=method, rsi=path, rdx=fnPtr -> rax=1/0
    size_t httpRouteDispatch = 0;   // rdi=reqMap -> rax=handlerResult
    size_t aiSilu = 0;              // rdi=ArrObj* -> rax=ArrObj* (x / (1 + exp(-x)))
    size_t aiGelu = 0;              // rdi=ArrObj* -> rax=ArrObj* (tanh approx via x87 exp)
    size_t fileAppend = 0;          // rdi=path(StrObj*), rsi=body(StrObj*) -> rax=1/0 (O_APPEND)
    size_t cryptoHexEncode = 0;     // rdi=StrObj* -> rax=StrObj* (lowercase hex)
    size_t cryptoConstantTimeEqual = 0; // rdi=StrObj*, rsi=StrObj* -> rax=1/0
    size_t syncMutexCreate = 0;     // -> rax=handle (1..64)
    size_t syncMutexLock = 0;       // rdi=handle -> rax=1/0
    size_t syncMutexUnlock = 0;     // rdi=handle -> rax=1/0
    size_t httpListenServe = 0;     // rdi=port -> blocking accept/dispatch/respond loop
    size_t cryptoRandomBytes = 0;   // rdi=len -> rax=StrObj* (SYS_getrandom)
    size_t syncAtomicCreate = 0;    // rdi=init -> rax=handle (1..64)
    size_t syncAtomicAdd = 0;       // rdi=handle, rsi=delta -> rax=newVal
    size_t syncAtomicGet = 0;       // rdi=handle -> rax=val
    size_t syncAtomicSet = 0;       // rdi=handle, rsi=val -> rax=1/0
    size_t syncAtomicCas = 0;       // rdi=handle, rsi=expected, rdx=desired -> rax=1/0
    size_t sysCwd = 0;              // -> rax=StrObj* (SYS_getcwd)
    size_t sysMkdir = 0;            // rdi=path(StrObj*) -> rax=1/0 (SYS_mkdir 0755)
    size_t netTcpListen = 0;        // rdi=host(StrObj*), rsi=port -> rax=fd (or -1)
    size_t netTcpAccept = 0;        // rdi=listenFd -> rax=clientFd (or -1)
    size_t netTcpConnect = 0;       // rdi=host(StrObj*), rsi=port -> rax=fd (or -1)
    size_t netSend = 0;             // rdi=fd, rsi=data(StrObj*) -> rax=bytesWritten
    size_t netRecv = 0;             // rdi=fd, rsi=maxBytes -> rax=StrObj*
    size_t netClose = 0;            // rdi=fd -> rax=1/0
    size_t wsAccept = 0;            // rdi=listenFd -> rax=clientFd (RFC 6455 handshake)
    size_t wsConnect = 0;           // rdi=host, rsi=port, rdx=path -> rax=clientFd
    size_t wsSendFrame = 0;         // rdi=fd, rsi=data(StrObj*), rdx=opcode -> rax=bytesSent
    size_t wsRecvFrame = 0;         // rdi=fd, rsi=maxBytes -> rax=StrObj*
    size_t wsCloseFrame = 0;        // rdi=fd, rsi=code, rdx=reason -> rax=1/0
    size_t wsLastOpcode = 0;        // rdi=fd -> rax=opcode
    size_t cryptoBase64Encode = 0;  // rdi=StrObj* -> rax=StrObj*
    size_t cryptoHexDecode = 0;     // rdi=StrObj* -> rax=StrObj*
    size_t cryptoSha1 = 0;          // rdi=StrObj* -> rax=StrObj* (20 raw bytes)
    size_t bufCreate = 0;           // rdi=cap -> rax=handle
    size_t bufFree = 0;             // rdi=handle -> rax=1/0
    size_t bufClear = 0;            // rdi=handle -> rax=1/0
    size_t bufReserve = 0;          // rdi=handle, rsi=cap -> rax=1/0
    size_t bufAppend = 0;           // rdi=handle, rsi=StrObj* -> rax=1/0
    size_t bufLength = 0;           // rdi=handle -> rax=len
    size_t bufCapacity = 0;         // rdi=handle -> rax=cap
    size_t bufGetByte = 0;          // rdi=handle, rsi=idx -> rax=byte (or -1)
    size_t bufToString = 0;         // rdi=handle -> rax=StrObj*
    size_t bufActiveCount = 0;      // -> rax=count
    size_t regexIsMatch = 0;        // rdi=pat(StrObj*), rsi=text(StrObj*) -> rax=1/0
    size_t regexFullMatch = 0;      // rdi=pat(StrObj*), rsi=text(StrObj*) -> rax=1/0
    size_t regexFind = 0;           // rdi=pat(StrObj*), rsi=text(StrObj*) -> rax=StrObj*
    size_t syncMutexIsLocked = 0;   // rdi=handle -> rax=1/0
    size_t sysChdir = 0;            // rdi=path(StrObj*) -> rax=1/0
    size_t sysRename = 0;           // rdi=old(StrObj*), rsi=new(StrObj*) -> rax=1/0
    size_t installFaultHandlers = 0; // installs async-signal-safe SIGILL/SIGABRT/SIGFPE/SIGSEGV handler
};

RuntimeStubs emitMinimalRuntimeStubs(CodeEmit& code);

// Tier 2 standalone ELF64 self-bundle footer ("NVB1AOT\0").
uint64_t fnv1a64(const char* data, size_t len);
bool writeBundledExecutable(const std::string& selfExePath,
                            const std::string& payloadSource,
                            const std::string& outputPath,
                            std::string& errorOut);
bool tryReadEmbeddedPayload(const char* argv0, std::string& payloadOut);

} // namespace aot
} // namespace nevaarize

#endif // NEVAARIZE_AOT_ELF_HPP
