/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * http_client_pool.hpp - Thread-local bounded HTTP keep-alive connection pool.
 */

#ifndef NEVAARIZE_STDLIB_HTTP_CLIENT_POOL_HPP
#define NEVAARIZE_STDLIB_HTTP_CLIENT_POOL_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace nevaarize {
namespace stdlib {

/**
 * Take one healthy idle connection matching key. Expired or stale sockets are
 * closed and discarded. Returns true only when fd and requests are populated.
 */
bool httpClientPoolTake(const std::string& key, int64_t nowMs, int64_t idleTimeoutMs,
                        int& fd, size_t& requests);

/**
 * Return a connection to the thread-local pool. When maxIdle is zero or the
 * pool is full, the oldest idle entry is closed to enforce the bound.
 */
void httpClientPoolPut(const std::string& key, int fd, size_t requests,
                       int64_t nowMs, size_t maxIdle);

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_HTTP_CLIENT_POOL_HPP
