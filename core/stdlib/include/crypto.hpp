/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * crypto.hpp - Dependency-free backend security primitives.
 */

#ifndef NEVAARIZE_STDLIB_CRYPTO_HPP
#define NEVAARIZE_STDLIB_CRYPTO_HPP

#include <cstdint>
#include <string>

namespace nevaarize {
namespace stdlib {

std::string cryptoRandomBytes(int64_t length);

std::string sha256Raw(const std::string& data);
std::string sha256Hex(const std::string& data);
std::string sha512Raw(const std::string& data);
std::string sha512Hex(const std::string& data);

std::string hmacSha256Raw(const std::string& key, const std::string& message);
std::string hmacSha256Hex(const std::string& key, const std::string& message);
std::string hmacSha512Raw(const std::string& key, const std::string& message);
std::string hmacSha512Hex(const std::string& key, const std::string& message);

std::string pbkdf2HmacSha256Raw(const std::string& password, const std::string& salt,
                                int64_t iterations, int64_t length);
std::string pbkdf2HmacSha256Hex(const std::string& password, const std::string& salt,
                                int64_t iterations, int64_t length);
std::string pbkdf2HmacSha512Raw(const std::string& password, const std::string& salt,
                                int64_t iterations, int64_t length);
std::string pbkdf2HmacSha512Hex(const std::string& password, const std::string& salt,
                                int64_t iterations, int64_t length);
std::string hkdfSha256(const std::string& ikm, const std::string& salt,
                       const std::string& info, int64_t length);

bool constantTimeEqual(const std::string& a, const std::string& b);

std::string chacha20Poly1305Encrypt(const std::string& key, const std::string& nonce,
                                    const std::string& plaintext, const std::string& aad);
std::string chacha20Poly1305Decrypt(const std::string& key, const std::string& nonce,
                                    const std::string& ciphertextAndTag, const std::string& aad);

std::string hexEncode(const std::string& data);
bool hexDecode(const std::string& text, std::string& out);

std::string base64Encode(const std::string& data);
bool base64Decode(const std::string& text, std::string& out);
std::string base64UrlEncode(const std::string& data);
bool base64UrlDecode(const std::string& text, std::string& out);

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_CRYPTO_HPP
