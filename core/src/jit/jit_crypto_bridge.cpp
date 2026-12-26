#include "jit_internal.hpp"
#include "crypto.hpp"
#include "crypto_asymmetric.hpp"
#include <ctime>
#include <vector>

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

void cryptoCopyError(char* destination, size_t capacity, const char* source) {
    if (!destination || capacity == 0) return;
    size_t pos = 0;
    while (source && *source && pos + 1 < capacity) {
        destination[pos++] = *source++;
    }
    destination[pos] = '\0';
}

template <typename Fn>
void* cryptoBridgeInvoke(Fn&& fn) {
    void* result = nullptr;
    char error[160];
    error[0] = '\0';
    try {
        std::string value = fn();
        result = jit_try_alloc_string_copy(value.data(), value.size());
    } catch (const std::exception& e) {
        cryptoCopyError(error, sizeof(error), e.what());
    } catch (...) {
        cryptoCopyError(error, sizeof(error), "Crypto runtime error");
    }
    if (error[0]) jit_raise_runtime_error(error);
    if (!result) jit_raise_runtime_error("Out of memory while allocating crypto result");
    return result;
}

} // namespace

extern "C" void* jit_crypto_random_bytes(int64_t length) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::cryptoRandomBytes(length);
    });
}

extern "C" void* jit_crypto_sha256(void* dataPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::sha256Raw(cryptoBridgeString(dataPtr));
    });
}

extern "C" void* jit_crypto_sha256_hex(void* dataPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::sha256Hex(cryptoBridgeString(dataPtr));
    });
}

extern "C" void* jit_crypto_sha512(void* dataPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::sha512Raw(cryptoBridgeString(dataPtr));
    });
}

extern "C" void* jit_crypto_sha512_hex(void* dataPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::sha512Hex(cryptoBridgeString(dataPtr));
    });
}

extern "C" void* jit_crypto_hmac_sha512(void* keyPtr, void* messagePtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::hmacSha512Raw(
            cryptoBridgeString(keyPtr), cryptoBridgeString(messagePtr));
    });
}

extern "C" void* jit_crypto_hmac_sha512_hex(void* keyPtr, void* messagePtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::hmacSha512Hex(
            cryptoBridgeString(keyPtr), cryptoBridgeString(messagePtr));
    });
}

extern "C" void* jit_crypto_hmac_sha256(void* keyPtr, void* messagePtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::hmacSha256Raw(
            cryptoBridgeString(keyPtr), cryptoBridgeString(messagePtr));
    });
}

extern "C" void* jit_crypto_hmac_sha256_hex(void* keyPtr, void* messagePtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::hmacSha256Hex(
            cryptoBridgeString(keyPtr), cryptoBridgeString(messagePtr));
    });
}

extern "C" void* jit_crypto_pbkdf2_hmac_sha256(void* passwordPtr, void* saltPtr,
                                               int64_t iterations, int64_t length) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::pbkdf2HmacSha256Raw(
            cryptoBridgeString(passwordPtr), cryptoBridgeString(saltPtr), iterations, length);
    });
}

extern "C" void* jit_crypto_pbkdf2_hmac_sha256_hex(void* passwordPtr, void* saltPtr,
                                                   int64_t iterations, int64_t length) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::pbkdf2HmacSha256Hex(
            cryptoBridgeString(passwordPtr), cryptoBridgeString(saltPtr), iterations, length);
    });
}

extern "C" void* jit_crypto_pbkdf2_hmac_sha512(void* passwordPtr, void* saltPtr,
                                               int64_t iterations, int64_t length) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::pbkdf2HmacSha512Raw(
            cryptoBridgeString(passwordPtr), cryptoBridgeString(saltPtr), iterations, length);
    });
}

extern "C" void* jit_crypto_pbkdf2_hmac_sha512_hex(void* passwordPtr, void* saltPtr,
                                                   int64_t iterations, int64_t length) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::pbkdf2HmacSha512Hex(
            cryptoBridgeString(passwordPtr), cryptoBridgeString(saltPtr), iterations, length);
    });
}

extern "C" void* jit_crypto_hkdf_sha256(void* ikmPtr, void* saltPtr, void* infoPtr,
                                        int64_t length) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::hkdfSha256(
            cryptoBridgeString(ikmPtr), cryptoBridgeString(saltPtr),
            cryptoBridgeString(infoPtr), length);
    });
}

extern "C" int64_t jit_crypto_constant_time_equal(void* leftPtr, void* rightPtr) {
    JITExecutionGuard guard;
    int64_t result = 0;
    char error[160];
    error[0] = '\0';
    try {
        result = nevaarize::stdlib::constantTimeEqual(
            cryptoBridgeString(leftPtr), cryptoBridgeString(rightPtr)) ? 1 : 0;
    } catch (const std::exception& e) {
        cryptoCopyError(error, sizeof(error), e.what());
    } catch (...) {
        cryptoCopyError(error, sizeof(error), "Crypto runtime error");
    }
    if (error[0]) jit_raise_runtime_error(error);
    return result;
}

extern "C" void* jit_crypto_chacha20_poly1305_encrypt(void* keyPtr, void* noncePtr,
                                                     void* plaintextPtr, void* aadPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::chacha20Poly1305Encrypt(
            cryptoBridgeString(keyPtr), cryptoBridgeString(noncePtr),
            cryptoBridgeString(plaintextPtr), cryptoBridgeString(aadPtr));
    });
}

extern "C" void* jit_crypto_chacha20_poly1305_decrypt(void* keyPtr, void* noncePtr,
                                                     void* ciphertextPtr, void* aadPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::chacha20Poly1305Decrypt(
            cryptoBridgeString(keyPtr), cryptoBridgeString(noncePtr),
            cryptoBridgeString(ciphertextPtr), cryptoBridgeString(aadPtr));
    });
}

extern "C" void* jit_crypto_hex_encode(void* dataPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::hexEncode(cryptoBridgeString(dataPtr));
    });
}

extern "C" void* jit_crypto_hex_decode(void* textPtr) {
    JITExecutionGuard guard;
    void* result = nullptr;
    char error[160];
    error[0] = '\0';
    bool invalid = false;
    try {
        std::string out;
        if (!nevaarize::stdlib::hexDecode(cryptoBridgeString(textPtr), out)) {
            invalid = true;
        } else {
            result = jit_try_alloc_string_copy(out.data(), out.size());
        }
    } catch (const std::exception& e) {
        cryptoCopyError(error, sizeof(error), e.what());
    } catch (...) {
        cryptoCopyError(error, sizeof(error), "Crypto runtime error");
    }
    if (error[0]) jit_raise_runtime_error(error);
    if (invalid) jit_raise_runtime_error("Invalid hexadecimal input");
    if (!result) jit_raise_runtime_error("Out of memory while allocating crypto result");
    return result;
}

extern "C" void* jit_crypto_base64_encode(void* dataPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::base64Encode(cryptoBridgeString(dataPtr));
    });
}

extern "C" void* jit_crypto_base64_decode(void* textPtr) {
    JITExecutionGuard guard;
    void* result = nullptr;
    char error[160];
    error[0] = '\0';
    bool invalid = false;
    try {
        std::string out;
        if (!nevaarize::stdlib::base64Decode(cryptoBridgeString(textPtr), out)) {
            invalid = true;
        } else {
            result = jit_try_alloc_string_copy(out.data(), out.size());
        }
    } catch (const std::exception& e) {
        cryptoCopyError(error, sizeof(error), e.what());
    } catch (...) {
        cryptoCopyError(error, sizeof(error), "Crypto runtime error");
    }
    if (error[0]) jit_raise_runtime_error(error);
    if (invalid) jit_raise_runtime_error("Invalid base64 input");
    if (!result) jit_raise_runtime_error("Out of memory while allocating crypto result");
    return result;
}

extern "C" void* jit_crypto_base64url_encode(void* dataPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::base64UrlEncode(cryptoBridgeString(dataPtr));
    });
}

extern "C" void* jit_crypto_base64url_decode(void* textPtr) {
    JITExecutionGuard guard;
    void* result = nullptr;
    char error[160];
    error[0] = '\0';
    bool invalid = false;
    try {
        std::string out;
        if (!nevaarize::stdlib::base64UrlDecode(cryptoBridgeString(textPtr), out)) {
            invalid = true;
        } else {
            result = jit_try_alloc_string_copy(out.data(), out.size());
        }
    } catch (const std::exception& e) {
        cryptoCopyError(error, sizeof(error), e.what());
    } catch (...) {
        cryptoCopyError(error, sizeof(error), "Crypto runtime error");
    }
    if (error[0]) jit_raise_runtime_error(error);
    if (invalid) jit_raise_runtime_error("Invalid base64url input");
    if (!result) jit_raise_runtime_error("Out of memory while allocating crypto result");
    return result;
}

extern "C" void* jit_crypto_x25519_public(void* privateKeyPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::x25519PublicKey(cryptoBridgeString(privateKeyPtr));
    });
}

extern "C" void* jit_crypto_x25519_shared(void* privateKeyPtr, void* peerPtr) {
    JITExecutionGuard guard;
    void* result = nullptr;
    char error[160];
    error[0] = '\0';
    try {
        std::string shared = nevaarize::stdlib::x25519SharedSecret(
            cryptoBridgeString(privateKeyPtr), cryptoBridgeString(peerPtr));
        bool allZero = true;
        for (unsigned char c : shared) {
            if (c != 0) {
                allZero = false;
                break;
            }
        }
        if (allZero) {
            cryptoCopyError(error, sizeof(error), "X25519 shared secret is all zero");
        } else {
            result = jit_try_alloc_string_copy(shared.data(), shared.size());
        }
    } catch (const std::exception& e) {
        cryptoCopyError(error, sizeof(error), e.what());
    } catch (...) {
        cryptoCopyError(error, sizeof(error), "Crypto runtime error");
    }
    if (error[0]) jit_raise_runtime_error(error);
    return result;
}

extern "C" void* jit_crypto_p256_public(void* privateKeyPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::p256PublicKey(cryptoBridgeString(privateKeyPtr));
    });
}

extern "C" void* jit_crypto_p256_sign(void* privateKeyPtr, void* messagePtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::p256Sign(
            cryptoBridgeString(privateKeyPtr), cryptoBridgeString(messagePtr));
    });
}

extern "C" int64_t jit_crypto_p256_verify(void* publicKeyPtr, void* messagePtr, void* signaturePtr) {
    JITExecutionGuard guard;
    try {
        return nevaarize::stdlib::p256Verify(cryptoBridgeString(publicKeyPtr),
            cryptoBridgeString(messagePtr), cryptoBridgeString(signaturePtr)) ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

extern "C" void* jit_crypto_ed25519_public(void* seedPtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::ed25519PublicKey(cryptoBridgeString(seedPtr));
    });
}

extern "C" void* jit_crypto_ed25519_sign(void* seedPtr, void* messagePtr) {
    JITExecutionGuard guard;
    return cryptoBridgeInvoke([&]() {
        return nevaarize::stdlib::ed25519Sign(
            cryptoBridgeString(seedPtr), cryptoBridgeString(messagePtr));
    });
}

extern "C" int64_t jit_crypto_ed25519_verify(void* publicKeyPtr, void* messagePtr, void* signaturePtr) {
    JITExecutionGuard guard;
    try {
        return nevaarize::stdlib::ed25519Verify(cryptoBridgeString(publicKeyPtr),
            cryptoBridgeString(messagePtr), cryptoBridgeString(signaturePtr)) ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

extern "C" int64_t jit_crypto_x509_verify(void* leafPtr, void* rootPtr, void* hostnamePtr,
                                           int64_t unixTime) {
    JITExecutionGuard guard;
    try {
        std::vector<std::string> chain{cryptoBridgeString(leafPtr)};
        std::vector<std::string> roots{cryptoBridgeString(rootPtr)};
        std::string error;
        int64_t now = unixTime > 0 ? unixTime : static_cast<int64_t>(std::time(nullptr));
        return nevaarize::stdlib::x509VerifyChain(chain, roots,
            cryptoBridgeString(hostnamePtr), now, error) ? 1 : 0;
    } catch (...) {
        return 0;
    }
}
