#include "resolver.hpp"
#include "stdio_io.hpp"
#include "ascii_ctype.hpp"

#include <arpa/inet.h>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace nevaarize {
namespace stdlib {

namespace {

std::string normalizeHostName(std::string value) {
    while (!value.empty() && value.back() == '.') {
        value.pop_back();
    }
    for (char& ch : value) {
        ch = static_cast<char>(nevaarize::ascii::toLower(static_cast<unsigned char>(ch)));
    }
    return value;
}

bool parsePortNumber(int port) {
    return port >= 0 && port <= 65535;
}

} // namespace

bool makeResolvedEndpoint(const std::string& ip, int port, ResolvedEndpoint& out) {
    if (!parsePortNumber(port) || ip.empty()) return false;
    out = ResolvedEndpoint{};
    sockaddr_in v4{};
    if (::inet_pton(AF_INET, ip.c_str(), &v4.sin_addr) == 1) {
        v4.sin_family = AF_INET;
        v4.sin_port = htons(static_cast<uint16_t>(port));
        out.family = AF_INET;
        out.length = sizeof(sockaddr_in);
        std::memcpy(&out.address, &v4, sizeof(v4));
        return true;
    }
    sockaddr_in6 v6{};
    if (::inet_pton(AF_INET6, ip.c_str(), &v6.sin6_addr) == 1) {
        v6.sin6_family = AF_INET6;
        v6.sin6_port = htons(static_cast<uint16_t>(port));
        out.family = AF_INET6;
        out.length = sizeof(sockaddr_in6);
        std::memcpy(&out.address, &v6, sizeof(v6));
        return true;
    }
    return false;
}

std::vector<ResolvedEndpoint> resolveViaHostsFile(const std::string& host, int port) {
    std::vector<ResolvedEndpoint> endpoints;
    if (!parsePortNumber(port) || host.empty()) return endpoints;
    const char* configured = std::getenv("NEVAARIZE_HOSTS_FILE");
    std::string path = (configured && *configured) ? configured : "/etc/hosts";
    std::string content;
    if (!nevaarize::stdio_io::readFile(path, content)) return endpoints;

    const std::string wanted = normalizeHostName(host);
    nevaarize::stdio_io::forEachLine(content, [&](std::string_view rawLine) {
        const size_t comment = rawLine.find('#');
        if (comment != std::string_view::npos) rawLine = rawLine.substr(0, comment);
        std::vector<std::string_view> tokens = nevaarize::stdio_io::whitespaceTokens(rawLine);
        if (tokens.empty()) return;
        std::string address(tokens[0]);
        bool matched = false;
        for (size_t i = 1; i < tokens.size(); ++i) {
            if (normalizeHostName(std::string(tokens[i])) == wanted) {
                matched = true;
                break;
            }
        }
        if (!matched) return;
        ResolvedEndpoint endpoint{};
        if (!makeResolvedEndpoint(address, port, endpoint)) return;
        for (const auto& existing : endpoints) {
            if (existing.length == endpoint.length &&
                std::memcmp(&existing.address, &endpoint.address, endpoint.length) == 0) {
                return;
            }
        }
        endpoints.push_back(endpoint);
    });
    return endpoints;
}

} // namespace stdlib
} // namespace nevaarize
