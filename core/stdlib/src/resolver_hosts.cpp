#include "resolver.hpp"

#include <arpa/inet.h>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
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
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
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
    std::ifstream file(path);
    if (!file) return endpoints;

    const std::string wanted = normalizeHostName(host);
    std::string line;
    while (std::getline(file, line)) {
        const size_t comment = line.find('#');
        if (comment != std::string::npos) line.resize(comment);
        std::istringstream tokens(line);
        std::string address;
        if (!(tokens >> address)) continue;
        std::string name;
        bool matched = false;
        while (tokens >> name) {
            if (normalizeHostName(name) == wanted) {
                matched = true;
                break;
            }
        }
        if (!matched) continue;
        ResolvedEndpoint endpoint{};
        if (!makeResolvedEndpoint(address, port, endpoint)) continue;
        bool duplicate = false;
        for (const auto& existing : endpoints) {
            if (existing.length == endpoint.length &&
                std::memcmp(&existing.address, &endpoint.address, endpoint.length) == 0) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) endpoints.push_back(endpoint);
    }
    return endpoints;
}

} // namespace stdlib
} // namespace nevaarize
