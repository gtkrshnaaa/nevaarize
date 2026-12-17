#include "resolver.hpp"
#include "stdio_io.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <string>
#include <unistd.h>
#include <vector>

namespace nevaarize {
namespace stdlib {

namespace {

uint16_t readU16(const uint8_t* data, size_t offset) {
    return static_cast<uint16_t>((static_cast<uint16_t>(data[offset]) << 8) |
                                 static_cast<uint16_t>(data[offset + 1]));
}

int resolveTimeoutMs() {
    const char* raw = std::getenv("NEVAARIZE_DNS_TIMEOUT_MS");
    if (!raw || !*raw) return 2000;
    char* end = nullptr;
    long value = std::strtol(raw, &end, 10);
    if (end == raw || *end != '\0' || value < 50 || value > 30000) return 2000;
    return static_cast<int>(value);
}

int resolveDnsPort() {
    const char* raw = std::getenv("NEVAARIZE_DNS_PORT");
    if (!raw || !*raw) return 53;
    char* end = nullptr;
    long value = std::strtol(raw, &end, 10);
    if (end == raw || *end != '\0' || value < 1 || value > 65535) return 53;
    return static_cast<int>(value);
}

std::vector<std::string> readNameServers() {
    std::vector<std::string> servers;
    const char* configured = std::getenv("NEVAARIZE_RESOLV_CONF");
    std::string path = (configured && *configured) ? configured : "/etc/resolv.conf";
    std::string content;
    if (!nevaarize::stdio_io::readFile(path, content)) return servers;
    nevaarize::stdio_io::forEachLine(content, [&](std::string_view rawLine) {
        const size_t hash = rawLine.find('#');
        const size_t semi = rawLine.find(';');
        size_t cut = std::min(hash, semi);
        if (cut != std::string_view::npos) rawLine = rawLine.substr(0, cut);
        std::vector<std::string_view> tokens = nevaarize::stdio_io::whitespaceTokens(rawLine);
        if (tokens.size() < 2 || tokens[0] != "nameserver") return;
        std::string address(tokens[1]);
        ResolvedEndpoint probe{};
        if (makeResolvedEndpoint(address, 53, probe)) {
            servers.push_back(address);
        }
    });
    return servers;
}

bool skipDnsName(const uint8_t* data, size_t size, size_t& offset) {
    size_t guard = 0;
    while (offset < size && guard++ < 256) {
        uint8_t label = data[offset];
        if (label == 0) {
            offset += 1;
            return true;
        }
        if ((label & 0xC0u) == 0xC0u) {
            if (offset + 2 > size) return false;
            offset += 2;
            return true;
        }
        if ((label & 0xC0u) != 0) return false;
        offset += static_cast<size_t>(label) + 1;
        if (offset > size) return false;
    }
    return false;
}

bool buildDnsQuery(const std::string& host, uint16_t qtype, uint16_t txid,
                   std::vector<uint8_t>& out) {
    std::string name = host;
    while (!name.empty() && name.back() == '.') name.pop_back();
    if (name.empty() || name.size() > 253) return false;
    out.clear();
    out.reserve(12 + name.size() + 6);
    out.push_back(static_cast<uint8_t>(txid >> 8));
    out.push_back(static_cast<uint8_t>(txid & 0xFF));
    out.push_back(0x01); out.push_back(0x00); // RD
    out.push_back(0x00); out.push_back(0x01); // QDCOUNT = 1
    out.push_back(0x00); out.push_back(0x00);
    out.push_back(0x00); out.push_back(0x00);
    out.push_back(0x00); out.push_back(0x00);
    size_t pos = 0;
    while (pos < name.size()) {
        size_t dot = name.find('.', pos);
        if (dot == std::string::npos) dot = name.size();
        size_t labelLen = dot - pos;
        if (labelLen == 0 || labelLen > 63) return false;
        out.push_back(static_cast<uint8_t>(labelLen));
        for (size_t i = pos; i < dot; ++i) {
            out.push_back(static_cast<uint8_t>(name[i]));
        }
        pos = dot + 1;
    }
    out.push_back(0x00);
    out.push_back(static_cast<uint8_t>(qtype >> 8));
    out.push_back(static_cast<uint8_t>(qtype & 0xFF));
    out.push_back(0x00);
    out.push_back(0x00);
    out.push_back(0x01); // IN
    return true;
}

bool parseDnsResponse(const uint8_t* data, size_t size, uint16_t txid,
                      uint16_t expectedType, int port,
                      std::vector<ResolvedEndpoint>& out) {
    if (size < 12 || readU16(data, 0) != txid) return false;
    uint16_t flags = readU16(data, 2);
    if ((flags & 0x8000u) == 0 || (flags & 0x0200u) != 0) return false;
    if ((flags & 0x000Fu) != 0) {
        return (flags & 0x000Fu) == 3; // NXDOMAIN is a definitive answer with no records
    }
    uint16_t qdcount = readU16(data, 4);
    uint16_t ancount = readU16(data, 6);
    size_t offset = 12;
    for (uint16_t i = 0; i < qdcount; ++i) {
        if (!skipDnsName(data, size, offset) || offset + 4 > size) return false;
        offset += 4;
    }
    for (uint16_t i = 0; i < ancount; ++i) {
        if (!skipDnsName(data, size, offset) || offset + 10 > size) return false;
        uint16_t type = readU16(data, offset);
        uint16_t klass = readU16(data, offset + 2);
        uint16_t rdlength = readU16(data, offset + 8);
        offset += 10;
        if (offset + rdlength > size) return false;
        if (klass == 1 && type == expectedType) {
            if (type == 1 && rdlength == 4) {
                char text[INET_ADDRSTRLEN] = {};
                if (::inet_ntop(AF_INET, data + offset, text, sizeof(text))) {
                    ResolvedEndpoint ep{};
                    if (makeResolvedEndpoint(text, port, ep)) out.push_back(ep);
                }
            } else if (type == 28 && rdlength == 16) {
                char text[INET6_ADDRSTRLEN] = {};
                if (::inet_ntop(AF_INET6, data + offset, text, sizeof(text))) {
                    ResolvedEndpoint ep{};
                    if (makeResolvedEndpoint(text, port, ep)) out.push_back(ep);
                }
            }
        }
        offset += rdlength;
    }
    return true;
}

bool queryServer(const ResolvedEndpoint& server, const std::string& host,
                 uint16_t qtype, int port, std::vector<ResolvedEndpoint>& out) {
    ResolvedEndpoint target = server;
    if (target.family == AF_INET) {
        sockaddr_in* addr = reinterpret_cast<sockaddr_in*>(&target.address);
        addr->sin_port = htons(static_cast<uint16_t>(resolveDnsPort()));
    } else if (target.family == AF_INET6) {
        sockaddr_in6* addr = reinterpret_cast<sockaddr_in6*>(&target.address);
        addr->sin6_port = htons(static_cast<uint16_t>(resolveDnsPort()));
    } else {
        return false;
    }
    static thread_local uint16_t counter = static_cast<uint16_t>(
        std::chrono::steady_clock::now().time_since_epoch().count() ^ ::getpid());
    uint16_t txid = ++counter;
    std::vector<uint8_t> query;
    if (!buildDnsQuery(host, qtype, txid, query)) return false;
    int fd = ::socket(server.family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    int timeoutMs = resolveTimeoutMs();
    bool gotResponse = false;
    ssize_t sent = ::sendto(fd, query.data(), query.size(), 0,
                            reinterpret_cast<const sockaddr*>(&target.address), target.length);
    if (sent == static_cast<ssize_t>(query.size())) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        for (;;) {
            auto now = std::chrono::steady_clock::now();
            if (now >= deadline) break;
            int remaining = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            pollfd pfd{};
            pfd.fd = fd;
            pfd.events = POLLIN;
            int ready = ::poll(&pfd, 1, remaining > 0 ? remaining : 1);
            if (ready <= 0) {
                if (ready < 0 && errno == EINTR) continue;
                break;
            }
            uint8_t response[4096];
            sockaddr_storage from{};
            socklen_t fromLen = sizeof(from);
            ssize_t received = ::recvfrom(fd, response, sizeof(response), 0,
                                          reinterpret_cast<sockaddr*>(&from), &fromLen);
            if (received <= 0) continue;
            if (parseDnsResponse(response, static_cast<size_t>(received), txid, qtype, port, out)) {
                gotResponse = true;
                break;
            }
        }
    }
    ::close(fd);
    return gotResponse;
}

} // namespace

std::vector<ResolvedEndpoint> resolveViaDns(const std::string& host, int port) {
    std::vector<ResolvedEndpoint> endpoints;
    if (host.empty() || port < 0 || port > 65535) return endpoints;
    for (const std::string& serverText : readNameServers()) {
        ResolvedEndpoint server{};
        if (!makeResolvedEndpoint(serverText, resolveDnsPort(), server)) continue;
        std::vector<ResolvedEndpoint> answers;
        bool answered = queryServer(server, host, 1, port, answers);
        if (!answered || answers.empty()) {
            bool answer6 = queryServer(server, host, 28, port, answers);
            (void)answer6;
        }
        if (!answers.empty()) {
            endpoints.insert(endpoints.end(), answers.begin(), answers.end());
            return endpoints;
        }
    }
    return endpoints;
}

} // namespace stdlib
} // namespace nevaarize
