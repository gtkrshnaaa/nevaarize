#include "http_transport.hpp"
#include "tls.hpp"
#include "resolver.hpp"
#include "harness.hpp"

#include <cerrno>
#include <cstring>
#include <memory>
#include <mutex>
#include <sys/socket.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace nevaarize {
namespace stdlib {
namespace {

struct TransportEntry {
    bool server = false;
    int listenFd = -1;
    TLSConnection conn;
    TLSConfig config;
    std::string lastError;
};

struct TransportState {
    std::mutex mutex;
    std::unordered_map<int64_t, std::shared_ptr<TransportEntry>> transports;
    int64_t nextHandle = 1;
    std::string lastError;
};
TransportState& transportState() {
    static TransportState state;
    return state;
}

std::vector<std::string> splitCsv(const std::string& text) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= text.size()) {
        size_t comma = text.find(',', start);
        size_t end = comma == std::string::npos ? text.size() : comma;
        std::string item = text.substr(start, end - start);
        size_t a = 0, b = item.size();
        while (a < b && (item[a] == ' ' || item[a] == '\t')) ++a;
        while (b > a && (item[b - 1] == ' ' || item[b - 1] == '\t')) --b;
        if (b > a) out.push_back(item.substr(a, b - a));
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return out;
}

std::shared_ptr<TransportEntry> lookupHandle(int64_t handle) {
    std::lock_guard<std::mutex> lock(transportState().mutex);
    auto it = transportState().transports.find(handle);
    return it == transportState().transports.end() ? nullptr : it->second;
}

void setError(const std::string& message) {
    std::lock_guard<std::mutex> lock(transportState().mutex);
    transportState().lastError = message;
}

int bindListener(const std::string& host, int port, std::string& error) {
    std::vector<ResolvedEndpoint> endpoints = resolveHostAddresses(host, port, true);
    for (const ResolvedEndpoint& endpoint : endpoints) {
        int fd = ::socket(endpoint.family, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) continue;
        int reuse = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        if (::bind(fd, reinterpret_cast<const sockaddr*>(&endpoint.address), endpoint.length) == 0 &&
            ::listen(fd, 128) == 0) {
            return fd;
        }
        ::close(fd);
    }
    error = "Cannot bind TLS listener";
    return -1;
}

} // namespace

int64_t httpTlsConnect(const std::string& host, int64_t port, const std::string& caFile,
                       const std::string& serverName, const std::string& alpnCsv) {
    std::string traceSpan = HarnessRuntime::instance().traceStart("tls.connect");
    if (host.empty() || port <= 0 || port > 65535 || caFile.empty()) {
        if (!traceSpan.empty()) HarnessRuntime::instance().traceEnd(traceSpan, "error");
        setError("Invalid TLS connect arguments");
        return -1;
    }
    TLSConfig config;
    std::string error;
    config.rootsDer = tlsLoadCertificates(caFile, error);
    if (config.rootsDer.empty()) {
        if (!traceSpan.empty()) HarnessRuntime::instance().traceEnd(traceSpan, "error");
        setError(error);
        return -1;
    }
    config.serverName = serverName;
    config.alpn = splitCsv(alpnCsv);
    auto entry = std::make_shared<TransportEntry>();
    if (!tlsConnect(entry->conn, host, static_cast<int>(port), config, error)) {
        if (!traceSpan.empty()) HarnessRuntime::instance().traceEnd(traceSpan, "error");
        setError(error);
        return -1;
    }
    std::lock_guard<std::mutex> lock(transportState().mutex);
    int64_t handle = transportState().nextHandle++;
    transportState().transports.emplace(handle, std::move(entry));
    transportState().lastError.clear();
    if (!traceSpan.empty()) HarnessRuntime::instance().traceEnd(traceSpan, "ok");
    return handle;
}

int64_t httpTlsListen(int64_t port, const std::string& certFile, const std::string& keyFile,
                      const std::string& alpnCsv, const std::string& bindAddr) {
    std::string traceSpan = HarnessRuntime::instance().traceStart("tls.listen");
    auto endTrace = [&](const char* status) {
        if (!traceSpan.empty()) HarnessRuntime::instance().traceEnd(traceSpan, status);
    };
    if (port < 0 || port > 65535 || certFile.empty() || keyFile.empty()) {
        endTrace("error");
        setError("Invalid TLS listen arguments");
        return -1;
    }
    auto entry = std::make_shared<TransportEntry>();
    entry->server = true;
    std::string error;
    entry->config.chainDer = tlsLoadCertificates(certFile, error);
    if (entry->config.chainDer.empty()) {
        endTrace("error");
        setError(error);
        return -1;
    }
    entry->config.privateKey32 = tlsLoadPrivateKey(keyFile, error);
    if (entry->config.privateKey32.size() != 32) {
        endTrace("error");
        setError(error.empty() ? "Unsupported TLS server private key" : error);
        return -1;
    }
    entry->config.alpn = splitCsv(alpnCsv);
    entry->listenFd = bindListener(bindAddr.empty() ? "127.0.0.1" : bindAddr,
                                   static_cast<int>(port), error);
    if (entry->listenFd < 0) {
        endTrace("error");
        setError(error);
        return -1;
    }
    std::lock_guard<std::mutex> lock(transportState().mutex);
    int64_t handle = transportState().nextHandle++;
    transportState().transports.emplace(handle, std::move(entry));
    transportState().lastError.clear();
    endTrace("ok");
    return handle;
}

int64_t httpTlsAccept(int64_t serverHandle) {
    std::string traceSpan = HarnessRuntime::instance().traceStart("tls.accept");
    auto endTrace = [&](const char* status) {
        if (!traceSpan.empty()) HarnessRuntime::instance().traceEnd(traceSpan, status);
    };
    auto server = lookupHandle(serverHandle);
    if (!server || !server->server || server->listenFd < 0) {
        endTrace("error");
        setError("Invalid TLS server handle");
        return -1;
    }
    int fd = -1;
    do {
        fd = ::accept4(server->listenFd, nullptr, nullptr, SOCK_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        endTrace("error");
        setError("TLS accept failed");
        return -1;
    }
    auto entry = std::make_shared<TransportEntry>();
    std::string error;
    if (!tlsAccept(entry->conn, fd, server->config, error)) {
        ::close(fd);
        endTrace("error");
        setError(error);
        return -1;
    }
    std::lock_guard<std::mutex> lock(transportState().mutex);
    int64_t handle = transportState().nextHandle++;
    transportState().transports.emplace(handle, std::move(entry));
    transportState().lastError.clear();
    endTrace("ok");
    return handle;
}

std::string httpTlsRead(int64_t handle, int64_t maxBytes) {
    auto entry = lookupHandle(handle);
    if (!entry || entry->server) {
        setError("Invalid TLS connection handle");
        return "";
    }
    if (maxBytes <= 0) maxBytes = 65536;
    if (maxBytes > 1048576) maxBytes = 1048576;
    bool eof = false;
    std::string error;
    std::string out = tlsRead(entry->conn, static_cast<size_t>(maxBytes), eof, error);
    if (!error.empty()) {
        setError(error);
        return "";
    }
    if (!eof && out.empty()) return "";
    return out;
}

int64_t httpTlsWrite(int64_t handle, const std::string& data) {
    auto entry = lookupHandle(handle);
    if (!entry || entry->server || data.empty() || data.size() > 1048576) return -1;
    std::string error;
    if (!tlsWrite(entry->conn, data, error)) {
        setError(error);
        return -1;
    }
    return static_cast<int64_t>(data.size());
}

int64_t httpTlsClose(int64_t handle) {
    std::shared_ptr<TransportEntry> entry;
    {
        std::lock_guard<std::mutex> lock(transportState().mutex);
        auto it = transportState().transports.find(handle);
        if (it == transportState().transports.end()) return 0;
        entry = it->second;
        transportState().transports.erase(it);
    }
    if (entry->server) {
        if (entry->listenFd >= 0) ::close(entry->listenFd);
        entry->listenFd = -1;
    } else {
        tlsClose(entry->conn);
    }
    return 1;
}

std::string httpTlsAlpn(int64_t handle) {
    auto entry = lookupHandle(handle);
    return entry ? entry->conn.alpn : "";
}

std::string httpTlsLastError() {
    std::lock_guard<std::mutex> lock(transportState().mutex);
    return transportState().lastError;
}

} // namespace stdlib
} // namespace nevaarize
