/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Net.hpp - TCP, UDP, and Unix socket runtime.
 */

#ifndef NEVAARIZE_STDLIB_NET_HPP
#define NEVAARIZE_STDLIB_NET_HPP

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace nevaarize {
namespace stdlib {

struct NetPacket {
    std::string data;
    std::string host;
    int64_t port = 0;
};

class NetRuntime {
public:
    static NetRuntime& instance();

    int64_t tcpListen(const std::string& host, int64_t port);
    int64_t tcpConnect(const std::string& host, int64_t port);
    int64_t tcpAccept(int64_t listenerHandle);
    int64_t unixListen(const std::string& path);
    int64_t unixConnect(const std::string& path);
    int64_t unixAccept(int64_t listenerHandle);
    int64_t sendData(int64_t handle, const std::string& data);
    std::string recvData(int64_t handle, int64_t maxBytes);
    int64_t closeSocket(int64_t handle);
    int64_t localPort(int64_t handle);
    int64_t setTimeout(int64_t handle, int64_t timeoutMs);
    int64_t udpBind(const std::string& host, int64_t port);
    int64_t udpSendTo(int64_t handle, const std::string& host, int64_t port, const std::string& data);
    NetPacket udpRecvFrom(int64_t handle, int64_t maxBytes);

private:
    struct SocketEntry {
        int fd = -1;
        std::mutex mutex;
    };

    NetRuntime() = default;
    std::shared_ptr<SocketEntry> lookup(int64_t handle) const;
    int64_t registerSocket(int fd);
    int64_t acceptInternal(int64_t listenerHandle);
    int openTcp(const std::string& host, int64_t port, bool listener, bool udp);

    mutable std::mutex handlesMutex;
    std::unordered_map<int64_t, std::shared_ptr<SocketEntry>> sockets;
    int64_t nextHandle = 1;
};

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_NET_HPP
