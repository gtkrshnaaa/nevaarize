#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr const char* kEchoBody = "{\"message\":\"hello\",\"count\":42}";

bool sendAll(int fd, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        return false;
    }
    return true;
}

bool recvWithTimeout(int fd, std::string& buffer) {
    char chunk[8192];
    for (;;) {
        ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
        if (n > 0) {
            buffer.append(chunk, static_cast<size_t>(n));
            return true;
        }
        if (n < 0 && errno == EINTR) continue;
        return false;
    }
}

struct Connection {
    int fd = -1;
    std::string buffer;

    bool connectTo(int port) {
        closeConnection();
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return false;
        int nodelay = 1;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
        timeval timeout{};
        timeout.tv_sec = 10;
        timeout.tv_usec = 0;
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(static_cast<uint16_t>(port));
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
            closeConnection();
            return false;
        }
        buffer.clear();
        return true;
    }

    void closeConnection() {
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
    }

    bool request(int port, const std::string& raw) {
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (fd < 0 && !connectTo(port)) return false;
            if (!sendAll(fd, raw)) {
                closeConnection();
                continue;
            }
            size_t headerEnd = buffer.find("\r\n\r\n");
            while (headerEnd == std::string::npos) {
                if (!recvWithTimeout(fd, buffer)) {
                    closeConnection();
                    return false;
                }
                headerEnd = buffer.find("\r\n\r\n");
            }
            const char* data = buffer.data();
            size_t contentLength = 0;
            bool closeConnectionAfter = false;
            size_t lineStart = buffer.find("\r\n");
            if (lineStart == std::string::npos || lineStart > headerEnd) {
                closeConnection();
                return false;
            }
            lineStart += 2;
            while (lineStart < headerEnd) {
                size_t lineEnd = buffer.find("\r\n", lineStart);
                if (lineEnd == std::string::npos || lineEnd > headerEnd) lineEnd = headerEnd;
                const char* line = data + lineStart;
                size_t length = lineEnd - lineStart;
                size_t colon = 0;
                while (colon < length && line[colon] != ':') ++colon;
                if (colon < length) {
                    size_t nameLength = colon;
                    size_t valueBegin = colon + 1;
                    size_t valueEnd = length;
                    while (valueBegin < valueEnd && (line[valueBegin] == ' ' || line[valueBegin] == '\t')) ++valueBegin;
                    while (valueEnd > valueBegin && (line[valueEnd - 1] == ' ' || line[valueEnd - 1] == '\t')) --valueEnd;
                    auto equalsLower = [&](const char* expected, size_t expectedLength) {
                        if (nameLength != expectedLength) return false;
                        for (size_t i = 0; i < nameLength; ++i) {
                            char ch = line[i];
                            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
                            if (ch != expected[i]) return false;
                        }
                        return true;
                    };
                    if (equalsLower("content-length", 14)) {
                        size_t parsed = 0;
                        for (size_t i = valueBegin; i < valueEnd; ++i) {
                            char ch = line[i];
                            if (ch < '0' || ch > '9') {
                                closeConnection();
                                return false;
                            }
                            parsed = parsed * 10 + static_cast<size_t>(ch - '0');
                        }
                        contentLength = parsed;
                    } else if (equalsLower("connection", 10)) {
                        if (valueEnd - valueBegin >= 5) {
                            for (size_t i = valueBegin; i + 5 <= valueEnd; ++i) {
                                static constexpr char kClose[] = "close";
                                bool match = true;
                                for (size_t j = 0; j < 5; ++j) {
                                    char ch = line[i + j];
                                    if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
                                    if (ch != kClose[j]) { match = false; break; }
                                }
                                if (match) { closeConnectionAfter = true; break; }
                            }
                        }
                    }
                }
                lineStart = lineEnd + 2;
            }
            size_t total = headerEnd + 4 + contentLength;
            while (buffer.size() < total) {
                if (!recvWithTimeout(fd, buffer)) {
                    closeConnection();
                    return false;
                }
            }
            if (total < buffer.size()) buffer.erase(0, total);
            else buffer.clear();
            if (closeConnectionAfter) closeConnection();
            return true;
        }
        return false;
    }
};

std::string makeRequest(bool echo) {
    if (!echo) {
        return "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
    }
    std::string body = kEchoBody;
    return "POST /echo HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\n"
           "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
}

} // namespace

int main(int argc, char** argv) {
    int port = 0;
    int threads = 8;
    int requests = 2000;
    int holdMs = 0;
    bool echo = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) port = std::atoi(argv[++i]);
        else if (arg == "--threads" && i + 1 < argc) threads = std::atoi(argv[++i]);
        else if (arg == "--requests" && i + 1 < argc) requests = std::atoi(argv[++i]);
        else if (arg == "--hold-ms" && i + 1 < argc) holdMs = std::atoi(argv[++i]);
        else if (arg == "--mode" && i + 1 < argc) echo = std::string(argv[++i]) == "echo";
    }
    if (port <= 0 || threads <= 0 || requests <= 0) {
        std::cerr << "usage: loadgen --port N --mode health|echo --threads T --requests R\n";
        return 2;
    }
    std::string request = makeRequest(echo);

    Connection warmup;
    for (int i = 0; i < 16; ++i) {
        if (!warmup.request(port, request)) {
            std::cerr << "warmup failed\n";
            return 1;
        }
    }
    warmup.closeConnection();

    std::atomic<int> ready{0};
    std::atomic<bool> start{false};
    std::atomic<long long> successes{0};
    std::atomic<long long> failures{0};
    std::atomic<int> completed{0};
    std::mutex completionMutex;
    std::condition_variable completionCv;
    bool releaseWorkers = holdMs <= 0;
    std::vector<std::thread> workers;
    workers.reserve(static_cast<size_t>(threads));
    for (int t = 0; t < threads; ++t) {
        int count = requests / threads + (t < requests % threads ? 1 : 0);
        workers.emplace_back([&, count]() {
            Connection connection;
            ready.fetch_add(1);
            while (!start.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            long long localSuccesses = 0;
            long long localFailures = 0;
            for (int i = 0; i < count; ++i) {
                if (connection.request(port, request)) ++localSuccesses;
                else ++localFailures;
            }
            successes.fetch_add(localSuccesses, std::memory_order_relaxed);
            failures.fetch_add(localFailures, std::memory_order_relaxed);
            if (holdMs > 0) {
                std::unique_lock<std::mutex> lock(completionMutex);
                completed.fetch_add(1);
                completionCv.notify_all();
                completionCv.wait(lock, [&]() { return releaseWorkers; });
            }
            connection.closeConnection();
        });
    }
    while (ready.load() < threads) std::this_thread::yield();
    auto begin = std::chrono::steady_clock::now();
    start.store(true, std::memory_order_release);
    auto emitResult = [&](std::chrono::steady_clock::time_point finish) {
        double seconds = std::chrono::duration<double>(finish - begin).count();
        std::cout << "{\"ok\":" << successes.load() << ",\"failures\":" << failures.load()
                  << ",\"seconds\":" << seconds
                  << ",\"rps\":" << (seconds > 0.0 ? successes.load() / seconds : 0.0) << "}\n";
        std::cout.flush();
    };
    if (holdMs > 0) {
        std::chrono::steady_clock::time_point finish;
        {
            std::unique_lock<std::mutex> lock(completionMutex);
            completionCv.wait(lock, [&]() { return completed.load() >= threads; });
            finish = std::chrono::steady_clock::now();
        }
        emitResult(finish);
        std::this_thread::sleep_for(std::chrono::milliseconds(holdMs));
        {
            std::lock_guard<std::mutex> lock(completionMutex);
            releaseWorkers = true;
        }
        completionCv.notify_all();
        for (auto& worker : workers) worker.join();
    } else {
        for (auto& worker : workers) worker.join();
        emitResult(std::chrono::steady_clock::now());
    }
    return failures.load() == 0 ? 0 : 1;
}
