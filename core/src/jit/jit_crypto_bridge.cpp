#include "jit_internal.hpp"
#include "crypto.hpp"

#include <stdexcept>
#include <string>

namespace {

std::string cryptoBridgeString(void* ptr) {
    if (!ptr) return "";
    const char* data = nullptr;
    size_t length = 0;
    jit_extract_string_view(ptr, data, length);
    return std::string(data ? data : "", length);
}

void* cryptoBridgeAlloc(const std::string& value) {
    return jit_alloc_string_n(value.data(), static_cast<int64_t>(value.size()));
}

} // namespace

extern "C" void* jit_crypto_random_bytes(int64_t length) {
    JITExecutionGuard guard;
    try {
        return cryptoBridgeAlloc(nevaarize::stdlib::cryptoRandomBytes(length));
    } catch (const std::exception& e) {
        jit_raise_runtime_error(e.what());
    }
    return nullptr;
}

extern "C" void* jit_crypto_sha256(void* dataPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeAlloc(nevaarize::stdlib::sha256Raw(cryptoBridgeString(dataPtr)));
}

extern "C" void* jit_crypto_sha256_hex(void* dataPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeAlloc(nevaarize::stdlib::sha256Hex(cryptoBridgeString(dataPtr)));
}

extern "C" void* jit_crypto_hmac_sha256(void* keyPtr, void* messagePtr) {
    JITExecutionGuard guard;
    return cryptoBridgeAlloc(nevaarize::stdlib::hmacSha256Raw(
        cryptoBridgeString(keyPtr), cryptoBridgeString(messagePtr)));
}

extern "C" void* jit_crypto_hmac_sha256_hex(void* keyPtr, void* messagePtr) {
    JITExecutionGuard guard;
    return cryptoBridgeAlloc(nevaarize::stdlib::hmacSha256Hex(
        cryptoBridgeString(keyPtr), cryptoBridgeString(messagePtr)));
}

extern "C" void* jit_crypto_pbkdf2_hmac_sha256(void* passwordPtr, void* saltPtr,
                                               int64_t iterations, int64_t length) {
    JITExecutionGuard guard;
    try {
        return cryptoBridgeAlloc(nevaarize::stdlib::pbkdf2HmacSha256Raw(
            cryptoBridgeString(passwordPtr), cryptoBridgeString(saltPtr), iterations, length));
    } catch (const std::exception& e) {
        jit_raise_runtime_error(e.what());
    }
    return nullptr;
}

extern "C" void* jit_crypto_pbkdf2_hmac_sha256_hex(void* passwordPtr, void* saltPtr,
                                                   int64_t iterations, int64_t length) {
    JITExecutionGuard guard;
    try {
        return cryptoBridgeAlloc(nevaarize::stdlib::pbkdf2HmacSha256Hex(
            cryptoBridgeString(passwordPtr), cryptoBridgeString(saltPtr), iterations, length));
    } catch (const std::exception& e) {
        jit_raise_runtime_error(e.what());
    }
    return nullptr;
}

extern "C" int64_t jit_crypto_constant_time_equal(void* leftPtr, void* rightPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::constantTimeEqual(
        cryptoBridgeString(leftPtr), cryptoBridgeString(rightPtr)) ? 1 : 0;
}

extern "C" void* jit_crypto_hex_encode(void* dataPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeAlloc(nevaarize::stdlib::hexEncode(cryptoBridgeString(dataPtr)));
}

extern "C" void* jit_crypto_hex_decode(void* textPtr) {
    JITExecutionGuard guard;
    std::string out;
    if (!nevaarize::stdlib::hexDecode(cryptoBridgeString(textPtr), out)) {
        jit_raise_runtime_error("Invalid hexadecimal input");
    }
    return cryptoBridgeAlloc(out);
}

extern "C" void* jit_crypto_base64_encode(void* dataPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeAlloc(nevaarize::stdlib::base64Encode(cryptoBridgeString(dataPtr)));
}

extern "C" void* jit_crypto_base64_decode(void* textPtr) {
    JITExecutionGuard guard;
    std::string out;
    if (!nevaarize::stdlib::base64Decode(cryptoBridgeString(textPtr), out)) {
        jit_raise_runtime_error("Invalid base64 input");
    }
    return cryptoBridgeAlloc(out);
}
