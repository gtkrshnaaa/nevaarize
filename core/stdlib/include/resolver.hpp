/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * resolver.hpp - Dependency-free Linux hostname resolution helpers.
 */

#ifndef NEVAARIZE_STDLIB_RESOLVER_HPP
#define NEVAARIZE_STDLIB_RESOLVER_HPP

#include <netinet/in.h>
#include <sys/socket.h>
#include <string>
#include <vector>

namespace nevaarize {
namespace stdlib {

struct ResolvedEndpoint {
    sockaddr_storage address{};
    socklen_t length = 0;
    int family = AF_UNSPEC;
};

bool makeResolvedEndpoint(const std::string& ip, int port, ResolvedEndpoint& out);
std::vector<ResolvedEndpoint> resolveViaHostsFile(const std::string& host, int port);
std::vector<ResolvedEndpoint> resolveViaDns(const std::string& host, int port);
std::vector<ResolvedEndpoint> resolveHostAddresses(const std::string& host, int port, bool passive);

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_RESOLVER_HPP
