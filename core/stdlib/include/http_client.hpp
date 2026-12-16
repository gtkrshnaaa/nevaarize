/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * http_client.hpp - Bounded dependency-free HTTP/1.1 client.
 */

#ifndef NEVAARIZE_STDLIB_HTTP_CLIENT_HPP
#define NEVAARIZE_STDLIB_HTTP_CLIENT_HPP

#include <cstdint>
#include <string>
#include <unordered_map>

namespace nevaarize {
namespace stdlib {

struct HTTPClientResponse {
    int statusCode = 0;
    std::string statusText;
    std::string body;
    std::unordered_map<std::string, std::string> headers;
    std::string error;

    bool ok() const { return statusCode > 0 && error.empty(); }
};

/**
 * Execute one bounded HTTP/1.1 request.
 *
 * Supported URLs are plain "http://host[:port][/path]". HTTPS is intentionally
 * rejected so services can keep TLS termination at an audited reverse proxy.
 */
HTTPClientResponse httpClientRequest(
    const std::string& method,
    const std::string& url,
    const std::unordered_map<std::string, std::string>& headers,
    const std::string& body,
    int64_t timeoutMs);

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_HTTP_CLIENT_HPP
