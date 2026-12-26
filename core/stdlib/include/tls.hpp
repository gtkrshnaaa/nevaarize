#ifndef NEVAARIZE_STDLIB_TLS_HPP
#define NEVAARIZE_STDLIB_TLS_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nevaarize {
namespace stdlib {

struct TLSConnection {
    int fd = -1;
    bool isServer = false;
    bool established = false;
    bool closed = false;
    std::string readKey;
    std::string writeKey;
    std::string readIv;
    std::string writeIv;
    uint64_t readSeq = 0;
    uint64_t writeSeq = 0;
    std::string alpn;
    std::string peerHost;
    std::string pendingApp;
    std::string hsBuffer;
};

struct TLSConfig {
    std::vector<std::string> chainDer;
    std::string privateKey32;
    std::vector<std::string> rootsDer;
    std::vector<std::string> alpn;
    std::string serverName;
    int timeoutMs = 5000;
};

std::vector<std::string> tlsLoadCertificates(const std::string& path, std::string& error);
std::string tlsLoadPrivateKey(const std::string& path, std::string& error);

bool tlsConnect(TLSConnection& conn, const std::string& host, int port, const TLSConfig& config,
                std::string& error);
bool tlsAccept(TLSConnection& conn, int acceptedFd, const TLSConfig& config, std::string& error);
bool tlsWrite(TLSConnection& conn, const std::string& data, std::string& error);
std::string tlsRead(TLSConnection& conn, size_t maxBytes, bool& eof, std::string& error);
void tlsClose(TLSConnection& conn);
void tlsFuzzInput(const std::string& data);

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_TLS_HPP
