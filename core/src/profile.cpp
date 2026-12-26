#include "profile.hpp"
#include "numeric_text.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <elf.h>
#include <fcntl.h>
#include <map>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <sys/time.h>
#include <ucontext.h>
#include <unistd.h>
#include <utility>
#include <vector>

extern "C" char __ehdr_start[];

namespace nevaarize::profile {
std::atomic<bool> g_profileActive{false};
namespace {

constexpr size_t kMaxSamples = 4096;
constexpr size_t kMaxSymbols = 100000;
constexpr size_t kMaxReportSymbols = 128;
constexpr size_t kMaxImageBytes = 64 * 1024 * 1024;

struct Sample {
    uintptr_t ip;
    uint64_t sequence;
};

struct JitSymbol {
    std::string name;
    uintptr_t start;
    size_t size;
};

struct ElfSymbol {
    std::string name;
    uintptr_t address;
    uint64_t size;
};

volatile sig_atomic_t g_sampleCount = 0;
volatile sig_atomic_t g_droppedSamples = 0;
Sample g_samples[kMaxSamples];
struct ProfileState {
    std::mutex mutex;
    std::vector<JitSymbol> jitSymbols;
    struct JitImage { uintptr_t base; size_t size; };
    std::vector<JitImage> jitImages;
    std::vector<ElfSymbol> elfSymbols;
    uintptr_t elfMin = 0;
    uintptr_t elfMax = 0;
};
ProfileState& profileState() {
    static ProfileState state;
    return state;
}

void sampleHandler(int, siginfo_t*, void* context) {
    if (!g_profileActive.load(std::memory_order_relaxed)) return;
    auto* uc = static_cast<ucontext_t*>(context);
    if (!uc) return;
    int count = g_sampleCount;
    if (count >= static_cast<int>(kMaxSamples)) {
        g_droppedSamples = g_droppedSamples + 1;
        return;
    }
    uintptr_t ip = static_cast<uintptr_t>(uc->uc_mcontext.gregs[REG_RIP]);
    g_samples[count].ip = ip;
    g_samples[count].sequence = static_cast<uint64_t>(count);
    g_sampleCount = count + 1;
}


bool readFileBounded(const char* path, std::string& data) {
    int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st {};
    if (::fstat(fd, &st) != 0 || st.st_size <= 0 ||
        static_cast<uint64_t>(st.st_size) > kMaxImageBytes) {
        ::close(fd);
        return false;
    }
    data.resize(static_cast<size_t>(st.st_size));
    size_t offset = 0;
    while (offset < data.size()) {
        ssize_t n = ::read(fd, data.data() + offset, data.size() - offset);
        if (n > 0) { offset += static_cast<size_t>(n); continue; }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    ::close(fd);
    return offset == data.size();
}

void loadElfSymbols() {
    profileState().elfSymbols.clear();
    profileState().elfMin = 0;
    profileState().elfMax = 0;
    std::string image;
    if (!readFileBounded("/proc/self/exe", image) || image.size() < sizeof(Elf64_Ehdr)) return;
    const uint8_t* base = reinterpret_cast<const uint8_t*>(image.data());
    if (base[EI_MAG0] != ELFMAG0 || base[EI_MAG1] != ELFMAG1 ||
        base[EI_MAG2] != ELFMAG2 || base[EI_MAG3] != ELFMAG3 || base[EI_CLASS] != ELFCLASS64) {
        return;
    }
    const Elf64_Ehdr* ehdr = reinterpret_cast<const Elf64_Ehdr*>(base);
    uintptr_t loadBias = 0;
    uintptr_t runtimeBase = reinterpret_cast<uintptr_t>(__ehdr_start);
    if (ehdr->e_type == ET_DYN) loadBias = runtimeBase;
    uintptr_t loadMin = UINTPTR_MAX;
    uintptr_t loadMax = 0;
    if (ehdr->e_phoff == 0 || ehdr->e_phnum == 0 ||
        ehdr->e_phoff + static_cast<uint64_t>(ehdr->e_phnum) * ehdr->e_phentsize > image.size() ||
        ehdr->e_phentsize != sizeof(Elf64_Phdr)) {
        return;
    }
    for (uint16_t i = 0; i < ehdr->e_phnum; ++i) {
        const Elf64_Phdr* ph = reinterpret_cast<const Elf64_Phdr*>(
            base + ehdr->e_phoff + static_cast<size_t>(i) * sizeof(Elf64_Phdr));
        if (ph->p_type != PT_LOAD || (ph->p_flags & PF_X) == 0) continue;
        if (ehdr->e_type == ET_EXEC) loadBias = 0;
        uintptr_t start = static_cast<uintptr_t>(ph->p_vaddr) + loadBias;
        uintptr_t end = start + static_cast<uintptr_t>(ph->p_memsz);
        if (start < loadMin) loadMin = start;
        if (end > loadMax) loadMax = end;
    }
    if (loadMin == UINTPTR_MAX) loadMin = runtimeBase;
    if (loadMax <= loadMin) return;
    profileState().elfMin = loadMin;
    profileState().elfMax = loadMax;
    if (ehdr->e_shoff == 0 || ehdr->e_shnum == 0 ||
        ehdr->e_shoff + static_cast<uint64_t>(ehdr->e_shnum) * ehdr->e_shentsize > image.size() ||
        ehdr->e_shentsize != sizeof(Elf64_Shdr)) {
        return;
    }
    for (uint16_t i = 0; i < ehdr->e_shnum; ++i) {
        const Elf64_Shdr* sh = reinterpret_cast<const Elf64_Shdr*>(
            base + ehdr->e_shoff + static_cast<size_t>(i) * sizeof(Elf64_Shdr));
        if (sh->sh_type != SHT_SYMTAB || sh->sh_link >= ehdr->e_shnum ||
            sh->sh_entsize != sizeof(Elf64_Sym) || sh->sh_offset + sh->sh_size > image.size()) {
            continue;
        }
        const Elf64_Shdr* strSh = reinterpret_cast<const Elf64_Shdr*>(
            base + ehdr->e_shoff + static_cast<size_t>(sh->sh_link) * sizeof(Elf64_Shdr));
        if (strSh->sh_offset + strSh->sh_size > image.size()) continue;
        const char* strtab = reinterpret_cast<const char*>(base + strSh->sh_offset);
        size_t strSize = static_cast<size_t>(strSh->sh_size);
        size_t count = static_cast<size_t>(sh->sh_size / sizeof(Elf64_Sym));
        for (size_t j = 0; j < count && profileState().elfSymbols.size() < kMaxSymbols; ++j) {
            const Elf64_Sym* sym = reinterpret_cast<const Elf64_Sym*>(
                base + sh->sh_offset + j * sizeof(Elf64_Sym));
            if (ELF64_ST_TYPE(sym->st_info) != STT_FUNC || sym->st_value == 0) continue;
            if (sym->st_name >= strSize) continue;
            const char* name = strtab + sym->st_name;
            if (!*name) continue;
            size_t len = 0;
            while (sym->st_name + len < strSize && name[len] != '\0') ++len;
            if (len == 0 || len > 255) continue;
            uintptr_t addr = static_cast<uintptr_t>(sym->st_value) + loadBias;
            if (addr < profileState().elfMin || addr >= profileState().elfMax) continue;
            profileState().elfSymbols.push_back({std::string(name, len), addr, sym->st_size});
        }
    }
    std::sort(profileState().elfSymbols.begin(), profileState().elfSymbols.end(),
              [](const ElfSymbol& a, const ElfSymbol& b) {
                  if (a.address != b.address) return a.address < b.address;
                  return a.name < b.name;
              });
}

std::string symbolFor(uintptr_t ip) {
    for (const JitSymbol& symbol : profileState().jitSymbols) {
        if (ip >= symbol.start && ip < symbol.start + symbol.size) return symbol.name;
    }
    for (const ProfileState::JitImage& image : profileState().jitImages) {
        if (image.base != 0 && image.size != 0 && ip >= image.base && ip < image.base + image.size) {
            return "<jit>";
        }
    }
    if (ip < profileState().elfMin || ip >= profileState().elfMax || profileState().elfSymbols.empty()) return "<unknown>";
    auto it = std::upper_bound(profileState().elfSymbols.begin(), profileState().elfSymbols.end(), ip,
                               [](uintptr_t value, const ElfSymbol& symbol) {
                                   return value < symbol.address;
                               });
    if (it == profileState().elfSymbols.begin()) return "<unknown>";
    --it;
    if (it->size != 0 && ip >= it->address + it->size) return "<unknown>";
    return it->name;
}

std::string xmlEscape(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    for (char ch : value) {
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out.push_back(ch); break;
        }
    }
    return out;
}

std::string jsonEscape(const std::string& value) {
    std::string out;
    out.reserve(value.size() + 8);
    const char* hex = "0123456789abcdef";
    for (unsigned char ch : value) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    out += "\\u00";
                    out.push_back(hex[ch >> 4]);
                    out.push_back(hex[ch & 0xF]);
                } else {
                    out.push_back(static_cast<char>(ch));
                }
        }
    }
    return out;
}

size_t countSamples() {
    int count = g_sampleCount;
    if (count < 0) count = 0;
    if (count > static_cast<int>(kMaxSamples)) count = static_cast<int>(kMaxSamples);
    return static_cast<size_t>(count);
}

} // namespace

void reset() {
    std::lock_guard<std::mutex> lock(profileState().mutex);
    g_sampleCount = 0;
    g_droppedSamples = 0;
    profileState().jitSymbols.clear();
    profileState().jitImages.clear();
}

void start() {
    reset();
    {
        std::lock_guard<std::mutex> lock(profileState().mutex);
        loadElfSymbols();
    }
    struct sigaction action {};
    action.sa_sigaction = sampleHandler;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&action.sa_mask);
    ::sigaction(SIGPROF, &action, nullptr);
    struct itimerval timer {};
    timer.it_interval.tv_usec = 1000;
    timer.it_value.tv_usec = 1000;
    g_profileActive.store(true, std::memory_order_release);
    ::setitimer(ITIMER_PROF, &timer, nullptr);
}

void stop() {
    g_profileActive.store(false, std::memory_order_release);
    struct itimerval timer {};
    ::setitimer(ITIMER_PROF, &timer, nullptr);
}

void registerJitSymbols(uintptr_t base, size_t size,
                        const std::vector<std::pair<std::string, uint64_t>>& offsets) {
    std::lock_guard<std::mutex> lock(profileState().mutex);
    profileState().jitImages.push_back({base, size});
    std::vector<std::pair<uint64_t, std::string>> sorted;
    sorted.reserve(offsets.size());
    for (const auto& entry : offsets) sorted.emplace_back(entry.second, entry.first);
    std::sort(sorted.begin(), sorted.end());
    for (size_t i = 0; i < sorted.size(); ++i) {
        uint64_t startOffset = sorted[i].first;
        uint64_t endOffset = i + 1 < sorted.size() ? sorted[i + 1].first : size;
        if (endOffset <= startOffset) endOffset = startOffset + 1;
        profileState().jitSymbols.push_back({sorted[i].second, base + startOffset,
                                static_cast<size_t>(endOffset - startOffset)});
    }
}

std::string toJson(const std::string& mode, int64_t wallNs, int64_t peakRssKb,
                   uint64_t codeBytes, uint64_t functionCount) {
    std::lock_guard<std::mutex> lock(profileState().mutex);
    size_t total = countSamples();
    std::map<std::string, uint64_t> counts;
    for (size_t i = 0; i < total; ++i) {
        counts[symbolFor(g_samples[i].ip)]++;
    }
    std::vector<std::pair<std::string, uint64_t>> ordered(counts.begin(), counts.end());
    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second > b.second;
        return a.first < b.first;
    });
    if (ordered.size() > kMaxReportSymbols) ordered.resize(kMaxReportSymbols);
    std::string out = "{\"profile\":{\"mode\":\"" + jsonEscape(mode) +
        "\",\"wallNs\":" + formatDecimal(wallNs) +
        ",\"peakRssKb\":" + formatDecimal(peakRssKb) +
        ",\"codeBytes\":" + formatDecimal(static_cast<int64_t>(codeBytes)) +
        ",\"functions\":" + formatDecimal(static_cast<int64_t>(functionCount)) +
        ",\"samples\":" + formatDecimal(static_cast<int64_t>(total)) +
        ",\"droppedSamples\":" + formatDecimal(static_cast<int64_t>(g_droppedSamples)) +
        ",\"symbols\":[";
    for (size_t i = 0; i < ordered.size(); ++i) {
        if (i > 0) out += ",";
        double share = total == 0 ? 0.0 : static_cast<double>(ordered[i].second) / static_cast<double>(total);
        std::string name = ordered[i].first.size() > 160 ? ordered[i].first.substr(0, 157) + "..." : ordered[i].first;
        char shareBuf[32];
        std::snprintf(shareBuf, sizeof(shareBuf), "%.6f", share);
        out += "{\"name\":\"" + jsonEscape(name) + "\",\"count\":" +
            formatDecimal(static_cast<int64_t>(ordered[i].second)) +
            ",\"share\":" + shareBuf + "}";
    }
    out += "],\"stacks\":[";
    for (size_t i = 0; i < ordered.size(); ++i) {
        if (i > 0) out += ",";
        std::string name = ordered[i].first.size() > 160 ? ordered[i].first.substr(0, 157) + "..." : ordered[i].first;
        out += "{\"frames\":[\"" + jsonEscape(name) + "\"],\"count\":" +
            formatDecimal(static_cast<int64_t>(ordered[i].second)) + "}";
    }
    out += "]}}";
    return out;
}

std::string toSvg(const std::string& mode, uint64_t samples) {
    std::lock_guard<std::mutex> lock(profileState().mutex);
    size_t total = countSamples();
    std::map<std::string, uint64_t> counts;
    for (size_t i = 0; i < total; ++i) counts[symbolFor(g_samples[i].ip)]++;
    std::vector<std::pair<std::string, uint64_t>> ordered(counts.begin(), counts.end());
    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second > b.second;
        return a.first < b.first;
    });
    if (ordered.size() > 32) ordered.resize(32);
    uint64_t sampleCount = samples == 0 ? total : samples;
    const int width = 960;
    const int rowHeight = 22;
    const int top = 42;
    int height = top + std::max<int>(1, static_cast<int>(ordered.size())) * rowHeight + 24;
    std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + std::to_string(width) +
        "\" height=\"" + std::to_string(height) + "\" viewBox=\"0 0 " + std::to_string(width) +
        " " + std::to_string(height) + "\">\n"
        "<rect width=\"100%\" height=\"100%\" fill=\"#111111\"/>\n"
        "<text x=\"16\" y=\"26\" fill=\"#f5f5f5\" font-family=\"monospace\" font-size=\"14\">" +
        xmlEscape("Nevaarize profile: " + mode + " (" + std::to_string(sampleCount) + " samples)") +
        "</text>\n";
    if (ordered.empty()) {
        out += "<text x=\"16\" y=\"" + std::to_string(top + 12) +
            "\" fill=\"#a3a3a3\" font-family=\"monospace\" font-size=\"12\">no samples captured</text>\n";
    }
    for (size_t i = 0; i < ordered.size(); ++i) {
        uint64_t count = ordered[i].second;
        double ratio = sampleCount == 0 ? 0.0 : static_cast<double>(count) / static_cast<double>(sampleCount);
        int barWidth = static_cast<int>(ratio * (width - 380));
        if (barWidth < 1 && count > 0) barWidth = 1;
        int y = top + static_cast<int>(i) * rowHeight;
        std::string name = ordered[i].first.size() > 48 ? ordered[i].first.substr(0, 45) + "..." : ordered[i].first;
        out += "<text x=\"12\" y=\"" + std::to_string(y + 14) +
            "\" fill=\"#d4d4d4\" font-family=\"monospace\" font-size=\"11\">" +
            xmlEscape(name) + "</text>\n";
        out += "<rect x=\"300\" y=\"" + std::to_string(y + 3) + "\" width=\"" +
            std::to_string(barWidth) + "\" height=\"14\" fill=\"#d4d4d4\"/>\n";
        out += "<text x=\"" + std::to_string(300 + barWidth + 6) + "\" y=\"" +
            std::to_string(y + 14) + "\" fill=\"#a3a3a3\" font-family=\"monospace\" font-size=\"11\">" +
            std::to_string(count) + "</text>\n";
    }
    out += "</svg>\n";
    return out;
}

} // namespace nevaarize::profile
