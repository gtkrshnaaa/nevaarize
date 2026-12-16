#include "net.hpp"
#include "harness.hpp"
#include "resolver.hpp"
#include "runtime_policy.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace nevaarize {
namespace stdlib {

namespace {

void closeFd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

} // namespace

NetRuntime& NetRuntime::instance() {
    static NetRuntime runtime;
    return runtime;
}

std::shared_ptr<NetRuntime::SocketEntry> NetRuntime::lookup(int64_t handle) const {
    std::lock_guard<std::mutex> lock(handlesMutex);
    auto it = sockets.find(handle);
    return it == sockets.end() ? nullptr : it->second;
}

int64_t NetRuntime::registerSocket(int fd) {
    auto entry = std::make_shared<SocketEntry>();
    entry->fd = fd;
    std::lock_guard<std::mutex> lock(handlesMutex);
    size_t limit = nevaarize::maxHandleLimit();
    if (limit != 0 && sockets.size() >= limit) {
        ::close(fd);
        return -1;
    }
    int64_t handle = nextHandle++;
    sockets.emplace(handle, std::move(entry));
    return handle;
}

int NetRuntime::openTcp(const std::string& host, int64_t port, bool listener, bool udp) {
    if (!HarnessRuntime::instance().hasCapability(CAP_NET)) return -1;
    if (port < 0 || port > 65535) return -1;
    int sockType = (udp ? SOCK_DGRAM : SOCK_STREAM) | SOCK_CLOEXEC;
    int protocol = udp ? IPPROTO_UDP : IPPROTO_TCP;
    std::vector<ResolvedEndpoint> endpoints =
        resolveHostAddresses(host, static_cast<int>(port), listener);
    int fd = -1;
    for (const ResolvedEndpoint& endpoint : endpoints) {
        fd = ::socket(endpoint.family, sockType, protocol);
        if (fd < 0) continue;
        int reuse = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        const sockaddr* address = reinterpret_cast<const sockaddr*>(&endpoint.address);
        bool ok = false;
        if (listener) {
            ok = ::bind(fd, address, endpoint.length) == 0 && (udp || ::listen(fd, 128) == 0);
        } else if (udp) {
            ok = true;
        } else if (::connect(fd, address, endpoint.length) == 0) {
            int nodelay = 1;
            ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
            ok = true;
        }
        if (ok) break;
        ::close(fd);
        fd = -1;
    }
    return fd;
}

int64_t NetRuntime::tcpListen(const std::string& host, int64_t port) {
    int fd = openTcp(host, port, true, false);
    if (fd < 0) return -1;
    return registerSocket(fd);
}

int64_t NetRuntime::tcpConnect(const std::string& host, int64_t port) {
    int fd = openTcp(host, port, false, false);
    if (fd < 0) return -1;
    return registerSocket(fd);
}

int64_t NetRuntime::tcpAccept(int64_t listenerHandle) {
    if (!HarnessRuntime::instance().hasCapability(CAP_NET)) return -1;
    return acceptInternal(listenerHandle);
}

int64_t NetRuntime::acceptInternal(int64_t listenerHandle) {
    auto entry = lookup(listenerHandle);
    if (!entry) return -1;
    int accepted = -1;
    {
        std::lock_guard<std::mutex> lock(entry->mutex);
        if (entry->fd < 0) return -1;
        do {
            accepted = ::accept4(entry->fd, nullptr, nullptr, SOCK_CLOEXEC);
        } while (accepted < 0 && errno == EINTR);
    }
    if (accepted < 0) return -1;
    return registerSocket(accepted);
}

int64_t NetRuntime::unixListen(const std::string& path) {
    if (!HarnessRuntime::instance().hasCapability(CAP_NET)) return -1;
    if (path.empty() || path.size() >= sizeof(sockaddr_un::sun_path)) return -1;
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    ::unlink(path.c_str());
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(fd, 128) != 0) {
        ::close(fd);
        ::unlink(path.c_str());
        return -1;
    }
    int64_t handle = registerSocket(fd);
    if (handle < 0) ::unlink(path.c_str());
    return handle;
}

int64_t NetRuntime::unixConnect(const std::string& path) {
    if (!HarnessRuntime::instance().hasCapability(CAP_NET)) return -1;
    if (path.empty() || path.size() >= sizeof(sockaddr_un::sun_path)) return -1;
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    return registerSocket(fd);
}

int64_t NetRuntime::unixAccept(int64_t listenerHandle) {
    if (!HarnessRuntime::instance().hasCapability(CAP_NET)) return -1;
    return acceptInternal(listenerHandle);
}

int64_t NetRuntime::sendData(int64_t handle, const std::string& data) {
    if (!HarnessRuntime::instance().hasCapability(CAP_NET)) return -1;
    auto entry = lookup(handle);
    if (!entry) return -1;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->fd < 0) return -1;
    size_t sent = 0;
    while (sent < data.size()) {
        ssize_t n = ::send(entry->fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        return sent == 0 ? -1 : static_cast<int64_t>(sent);
    }
    return static_cast<int64_t>(sent);
}

std::string NetRuntime::recvData(int64_t handle, int64_t maxBytes) {
    if (!HarnessRuntime::instance().hasCapability(CAP_NET)) return "";
    auto entry = lookup(handle);
    if (!entry) return "";
    size_t want = maxBytes <= 0 ? 65536u : static_cast<size_t>(maxBytes);
    if (want > (1ull << 30)) want = 1ull << 30;
    std::string buffer;
    try {
        buffer.resize(want);
    } catch (...) {
        return "";
    }
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->fd < 0) return "";
    while (true) {
        ssize_t n = ::recv(entry->fd, buffer.data(), buffer.size(), 0);
        if (n > 0) {
            buffer.resize(static_cast<size_t>(n));
            return buffer;
        }
        if (n < 0 && errno == EINTR) continue;
        return "";
    }
}

int64_t NetRuntime::closeSocket(int64_t handle) {
    std::shared_ptr<SocketEntry> entry;
    {
        std::lock_guard<std::mutex> lock(handlesMutex);
        auto it = sockets.find(handle);
        if (it == sockets.end()) return 0;
        entry = it->second;
        sockets.erase(it);
    }
    std::lock_guard<std::mutex> lock(entry->mutex);
    closeFd(entry->fd);
    return 1;
}

int64_t NetRuntime::localPort(int64_t handle) {
    auto entry = lookup(handle);
    if (!entry) return -1;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->fd < 0) return -1;
    sockaddr_storage addr{};
    socklen_t len = sizeof(addr);
    if (::getsockname(entry->fd, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return -1;
    if (addr.ss_family == AF_INET) {
        return ntohs(reinterpret_cast<sockaddr_in*>(&addr)->sin_port);
    }
    if (addr.ss_family == AF_INET6) {
        return ntohs(reinterpret_cast<sockaddr_in6*>(&addr)->sin6_port);
    }
    return -1;
}

int64_t NetRuntime::setTimeout(int64_t handle, int64_t timeoutMs) {
    auto entry = lookup(handle);
    if (!entry) return 0;
    if (timeoutMs < 0) timeoutMs = 0;
    timeval tv{};
    tv.tv_sec = static_cast<time_t>(timeoutMs / 1000);
    tv.tv_usec = static_cast<suseconds_t>((timeoutMs % 1000) * 1000);
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->fd < 0) return 0;
    int ok = ::setsockopt(entry->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0 &&
             ::setsockopt(entry->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0;
    return ok ? 1 : 0;
}

int64_t NetRuntime::udpBind(const std::string& host, int64_t port) {
    int fd = openTcp(host, port, true, true);
    if (fd < 0) return -1;
    return registerSocket(fd);
}

int64_t NetRuntime::udpSendTo(int64_t handle, const std::string& host, int64_t port, const std::string& data) {
    if (!HarnessRuntime::instance().hasCapability(CAP_NET)) return -1;
    if (port < 0 || port > 65535) return -1;
    auto entry = lookup(handle);
    if (!entry) return -1;
    std::vector<ResolvedEndpoint> endpoints =
        resolveHostAddresses(host, static_cast<int>(port), false);
    if (endpoints.empty()) return -1;
    ssize_t total = -1;
    for (const ResolvedEndpoint& endpoint : endpoints) {
        std::lock_guard<std::mutex> lock(entry->mutex);
        if (entry->fd < 0) break;
        ssize_t n = ::sendto(entry->fd, data.data(), data.size(), 0,
                             reinterpret_cast<const sockaddr*>(&endpoint.address), endpoint.length);
        if (n >= 0) {
            total = n;
            break;
        }
    }
    return static_cast<int64_t>(total);
}

NetPacket NetRuntime::udpRecvFrom(int64_t handle, int64_t maxBytes) {
    NetPacket packet;
    if (!HarnessRuntime::instance().hasCapability(CAP_NET)) return packet;
    auto entry = lookup(handle);
    if (!entry) return packet;
    size_t want = maxBytes <= 0 ? 65536u : static_cast<size_t>(maxBytes);
    if (want > (1ull << 30)) want = 1ull << 30;
    try {
        packet.data.resize(want);
    } catch (...) {
        return packet;
    }
    sockaddr_storage addr{};
    socklen_t addrLen = sizeof(addr);
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->fd < 0) return packet;
    ssize_t n;
    do {
        n = ::recvfrom(entry->fd, packet.data.data(), packet.data.size(), 0,
                       reinterpret_cast<sockaddr*>(&addr), &addrLen);
    } while (n < 0 && errno == EINTR);
    if (n <= 0) {
        packet.data.clear();
        return packet;
    }
    packet.data.resize(static_cast<size_t>(n));
    char hostBuf[INET6_ADDRSTRLEN] = {0};
    if (addr.ss_family == AF_INET) {
        sockaddr_in* v4 = reinterpret_cast<sockaddr_in*>(&addr);
        if (::inet_ntop(AF_INET, &v4->sin_addr, hostBuf, sizeof(hostBuf))) {
            packet.host = hostBuf;
        }
        packet.port = ntohs(v4->sin_port);
    } else if (addr.ss_family == AF_INET6) {
        sockaddr_in6* v6 = reinterpret_cast<sockaddr_in6*>(&addr);
        if (::inet_ntop(AF_INET6, &v6->sin6_addr, hostBuf, sizeof(hostBuf))) {
            packet.host = hostBuf;
        }
        packet.port = ntohs(v6->sin6_port);
    }
    return packet;
}

} // namespace stdlib
} // namespace nevaarize
