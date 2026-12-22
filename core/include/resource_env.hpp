/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * ResourceEnv.hpp - Presence-aware resource policy environment parsing.
 */

#ifndef NEVAARIZE_RESOURCE_ENV_HPP
#define NEVAARIZE_RESOURCE_ENV_HPP

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>

namespace nevaarize {

struct SizeEnvValue {
    bool present = false;
    bool valid = false;
    size_t value = 0;
};

struct I64EnvValue {
    bool present = false;
    bool valid = false;
    int64_t value = 0;
};

inline bool parseBooleanishEnv(const char* name) {
    const char* raw = std::getenv(name);
    return raw && raw[0] != '\0' && raw[0] != '0';
}

inline SizeEnvValue inspectSizeEnv(const char* name) {
    SizeEnvValue result;
    const char* raw = std::getenv(name);
    if (!raw) return result;
    result.present = true;
    if (!*raw) return result;
    if (raw[0] == '-' || raw[0] == '+') return result;
    for (const char* cursor = raw; *cursor; ++cursor) {
        if (*cursor < '0' || *cursor > '9') return result;
    }
    errno = 0;
    char* end = nullptr;
    unsigned long long parsed = std::strtoull(raw, &end, 10);
    if (end == raw || *end != '\0') return result;
    if (errno == ERANGE || parsed > static_cast<unsigned long long>(
            std::numeric_limits<size_t>::max())) {
        result.valid = true;
        result.value = std::numeric_limits<size_t>::max();
        return result;
    }
    result.valid = true;
    result.value = static_cast<size_t>(parsed);
    return result;
}

inline I64EnvValue inspectI64Env(const char* name) {
    I64EnvValue result;
    const char* raw = std::getenv(name);
    if (!raw) return result;
    result.present = true;
    if (!*raw) return result;
    const char* cursor = raw;
    if (*cursor == '+' || *cursor == '-') ++cursor;
    if (!*cursor) return result;
    for (; *cursor; ++cursor) {
        if (*cursor < '0' || *cursor > '9') return result;
    }
    errno = 0;
    char* end = nullptr;
    long long parsed = std::strtoll(raw, &end, 10);
    if (end == raw || *end != '\0' || errno == ERANGE) return result;
    result.valid = true;
    result.value = static_cast<int64_t>(parsed);
    return result;
}

inline size_t parseSizeEnv(const char* name, size_t fallback) {
    SizeEnvValue parsed = inspectSizeEnv(name);
    return parsed.valid ? parsed.value : fallback;
}

inline int64_t parseI64Env(const char* name, int64_t fallback) {
    I64EnvValue parsed = inspectI64Env(name);
    return parsed.valid ? parsed.value : fallback;
}

} // namespace nevaarize

#endif // NEVAARIZE_RESOURCE_ENV_HPP
