/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * crypto_asymmetric.hpp - Dependency-free X25519, P-256 ECDSA, Ed25519, and X.509.
 */

#ifndef NEVAARIZE_STDLIB_CRYPTO_ASYMMETRIC_HPP
#define NEVAARIZE_STDLIB_CRYPTO_ASYMMETRIC_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace nevaarize {
namespace stdlib {

struct X509Certificate {
    std::string der;
    std::string tbsDer;
    std::string signatureAlgorithm; // p256-sha256 or ed25519
    std::string signature;
    std::string publicKeyAlgorithm; // p256 or ed25519
    std::string publicKey;
    std::string subjectDer;
    std::string issuerDer;
    std::string commonName;
    std::vector<std::string> dnsNames;
    int64_t notBefore = 0;
    int64_t notAfter = 0;
    bool isCA = false;
    int64_t pathLen = -1;
    bool hasKeyUsage = false;
    uint32_t keyUsageBits = 0;
    bool hasExtendedKeyUsage = false;
    bool serverAuth = false;
    bool clientAuth = false;
};

std::string x25519PublicKey(const std::string& privateKey);
std::string x25519SharedSecret(const std::string& privateKey, const std::string& peerPublicKey);

std::string p256PublicKey(const std::string& privateKey);
std::string p256Sign(const std::string& privateKey, const std::string& message);
bool p256Verify(const std::string& publicKey, const std::string& message, const std::string& derSignature);

std::string ed25519PublicKey(const std::string& seed);
std::string ed25519Sign(const std::string& seed, const std::string& message);
bool ed25519Verify(const std::string& publicKey, const std::string& message, const std::string& signature);

bool cryptoSignatureVerify(const std::string& algorithm, const std::string& publicKey,
                           const std::string& message, const std::string& signature);
std::string cryptoSignatureSign(const std::string& algorithm, const std::string& privateKey,
                                const std::string& message);

bool x509Parse(const std::string& der, X509Certificate& out, std::string& error);
bool x509CheckHostname(const X509Certificate& cert, const std::string& hostname);
bool x509CheckValidity(const X509Certificate& cert, int64_t unixTime);
bool x509VerifySignature(const X509Certificate& child, const X509Certificate& issuer);
bool x509VerifyChain(const std::vector<std::string>& chainDer,
                     const std::vector<std::string>& rootsDer,
                     const std::string& hostname,
                     int64_t unixTime,
                     std::string& error);
bool parseP256PrivateKey(const std::string& keyDer, std::string& privateKey32);

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_CRYPTO_ASYMMETRIC_HPP
