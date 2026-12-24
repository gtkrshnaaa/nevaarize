#include "resolver.hpp"

#include <algorithm>
#include "ascii_ctype.hpp"
#include <arpa/inet.h>
#include <cctype>
#include <string>
#include <vector>

namespace nevaarize {
namespace stdlib {

namespace {

bool isLoopbackName(const std::string& host) {
    std::string value = host;
    while (!value.empty() && value.back() == '.') value.pop_back();
    for (char& ch : value) {
        ch = static_cast<char>(nevaarize::ascii::toLower(static_cast<unsigned char>(ch)));
    }
    return value == "localhost";
}

} // namespace

std::vector<ResolvedEndpoint> resolveHostAddresses(const std::string& host, int port, bool passive) {
    std::vector<ResolvedEndpoint> endpoints;
    if (port < 0 || port > 65535) return endpoints;

    if (host.empty()) {
        const char* addresses[2] = {
            passive ? "0.0.0.0" : "127.0.0.1",
            passive ? "::" : "::1"
        };
        for (const char* text : addresses) {
            ResolvedEndpoint endpoint{};
            if (makeResolvedEndpoint(text, port, endpoint)) endpoints.push_back(endpoint);
        }
        return endpoints;
    }

    ResolvedEndpoint numeric{};
    if (makeResolvedEndpoint(host, port, numeric)) {
        endpoints.push_back(numeric);
        return endpoints;
    }

    endpoints = resolveViaHostsFile(host, port);
    if (!endpoints.empty()) return endpoints;

    if (isLoopbackName(host)) {
        for (const char* text : {"127.0.0.1", "::1"}) {
            ResolvedEndpoint endpoint{};
            if (makeResolvedEndpoint(text, port, endpoint)) endpoints.push_back(endpoint);
        }
        return endpoints;
    }

    return resolveViaDns(host, port);
}

} // namespace stdlib
} // namespace nevaarize
