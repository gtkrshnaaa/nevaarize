bool HTTPServer::bindAndListen() {
#ifdef __linux__
    if (serverSocket_.load() >= 0) return true;
    int boundSocket = -1;
    if (!unixPath_.empty()) {
        if (unixPath_.size() >= sizeof(sockaddr_un::sun_path)) {
            throw std::runtime_error("Unix HTTP socket path is too long");
        }
        int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) throw std::runtime_error("Failed to create Unix HTTP socket");
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, unixPath_.c_str(), unixPath_.size() + 1);
        ::unlink(unixPath_.c_str());
        if (::bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
            ::close(fd);
            throw std::runtime_error("Failed to bind Unix HTTP socket: " + unixPath_);
        }
        if (::listen(fd, 128) < 0) {
            ::close(fd);
            throw std::runtime_error("Failed to listen on Unix HTTP socket: " + unixPath_);
        }
        boundSocket = fd;
    } else {
        if (port_ < 0 || port_ > 65535) {
            throw std::runtime_error("Invalid HTTP server port: " + nevaarize::formatDecimal(port_));
        }
        std::vector<nevaarize::stdlib::ResolvedEndpoint> endpoints =
            nevaarize::stdlib::resolveHostAddresses(bindAddress_, port_, true);
        if (endpoints.empty()) {
            throw std::runtime_error("Failed to resolve HTTP bind address: " + bindAddress_);
        }
        for (const auto& endpoint : endpoints) {
            int fd = ::socket(endpoint.family, SOCK_STREAM | SOCK_CLOEXEC, 0);
            if (fd < 0) continue;
            int opt = 1;
            ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
            const sockaddr* address = reinterpret_cast<const sockaddr*>(&endpoint.address);
            if (::bind(fd, address, endpoint.length) != 0) {
                ::close(fd);
                continue;
            }
            if (port_ == 0) {
                sockaddr_storage boundAddr{};
                socklen_t boundLen = sizeof(boundAddr);
                if (::getsockname(fd, reinterpret_cast<sockaddr*>(&boundAddr), &boundLen) == 0) {
                    if (boundAddr.ss_family == AF_INET) {
                        port_ = static_cast<int>(ntohs(reinterpret_cast<sockaddr_in*>(&boundAddr)->sin_port));
                    } else if (boundAddr.ss_family == AF_INET6) {
                        port_ = static_cast<int>(ntohs(reinterpret_cast<sockaddr_in6*>(&boundAddr)->sin6_port));
                    }
                }
            }
            if (::listen(fd, 128) < 0) {
                ::close(fd);
                continue;
            }
            boundSocket = fd;
            break;
        }
        if (boundSocket < 0) {
            throw std::runtime_error("Failed to bind HTTP server to " + bindAddress_ + ":" + nevaarize::formatDecimal(port_));
        }
    }
    serverSocket_.store(boundSocket);
    if (wakePipeRead_ < 0 || wakePipeWrite_ < 0) {
        int pipeFds[2] = {-1, -1};
        if (::pipe(pipeFds) == 0) {
            ::fcntl(pipeFds[0], F_SETFL, O_NONBLOCK);
            ::fcntl(pipeFds[1], F_SETFL, O_NONBLOCK);
            wakePipeRead_ = pipeFds[0];
            wakePipeWrite_ = pipeFds[1];
        }
    }
    startWorkers();
    running_.store(true);
    return true;
#else
    throw std::runtime_error("HTTP server only supported on Linux");
#endif
}

void HTTPServer::acceptLoop() {
#ifdef __linux__
    const int epfd = ::epoll_create1(EPOLL_CLOEXEC);
    if (epfd < 0) {
        return;
    }
    epollFd_.store(epfd, std::memory_order_release);
    auto armFd = [&](int fd, uint32_t events) -> bool {
        epoll_event event{};
        event.events = events;
        event.data.fd = fd;
        return ::epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &event) == 0;
    };
    auto disarmFd = [&](int fd) {
        ::epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
    };
    int listener = serverSocket_.load(std::memory_order_acquire);
    if (listener >= 0) armFd(listener, EPOLLIN);
    if (wakePipeRead_ >= 0) armFd(wakePipeRead_, EPOLLIN);

    epoll_event events[128];
    while (running_.load(std::memory_order_acquire)) {
        int ready = ::epoll_wait(epfd, events, 128, 100);
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ready == 0) continue;
        for (int i = 0; i < ready; ++i) {
            const int fd = events[i].data.fd;
            if (wakePipeRead_ >= 0 && fd == wakePipeRead_) {
                char drain[64];
                while (::read(wakePipeRead_, drain, sizeof(drain)) > 0) {}
                continue;
            }
            const int currentListener = serverSocket_.load(std::memory_order_acquire);
            if (currentListener >= 0 && fd == currentListener && (events[i].events & EPOLLIN)) {
                nevaarize::ResourceBudget::instance().refreshIfDue();
                size_t maxConnections = nevaarize::httpMaxConnectionsLimit();
                sockaddr_storage clientAddr{};
                socklen_t clientLen = sizeof(clientAddr);
                int clientSocket = ::accept4(currentListener, reinterpret_cast<sockaddr*>(&clientAddr),
                                             &clientLen, SOCK_CLOEXEC);
                if (clientSocket < 0) continue;
                int nodelay = 1;
                ::setsockopt(clientSocket, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
                constexpr int64_t kReceivePollTimeoutMs = 50;
                int64_t sliceMs = readTimeoutMs_ > 0 ? std::min<int64_t>(readTimeoutMs_, kReceivePollTimeoutMs)
                                                     : kReceivePollTimeoutMs;
                timeval tv{};
                tv.tv_sec = static_cast<time_t>(sliceMs / 1000);
                tv.tv_usec = static_cast<suseconds_t>((sliceMs % 1000) * 1000);
                ::setsockopt(clientSocket, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                if (writeTimeoutMs_ > 0) {
                    timeval wtv{};
                    wtv.tv_sec = static_cast<time_t>(writeTimeoutMs_ / 1000);
                    wtv.tv_usec = static_cast<suseconds_t>((writeTimeoutMs_ % 1000) * 1000);
                    ::setsockopt(clientSocket, SOL_SOCKET, SO_SNDTIMEO, &wtv, sizeof(wtv));
                }
                acceptedClients_.fetch_add(1);
                int64_t activeSlot = activeClients_.fetch_add(1);
                if (maxConnections != 0 && activeSlot >= static_cast<int64_t>(maxConnections)) {
                    activeClients_.fetch_sub(1);
                    rejectedRequests_.fetch_add(1);
                    HTTPResponse res;
                    res.setStatus(503, "Service Unavailable");
                    res.setJSON("{\"error\":\"Server overloaded\"}");
                    std::string payload = res.build();
                    size_t sent = sendAllWithTimeout(clientSocket, payload.data(), payload.size(), writeTimeoutMs_);
                    if (sent > 0) fallbackBytesOut_.fetch_add(static_cast<int64_t>(sent));
                    ::shutdown(clientSocket, SHUT_WR);
                    const int64_t drainDeadline = steadyNowMs() + 100;
                    char drainBuffer[2048];
                    while (steadyNowMs() < drainDeadline) {
                        int waitMs = static_cast<int>(std::min<int64_t>(drainDeadline - steadyNowMs(), 25));
                        if (waitMs <= 0) break;
                        pollfd drainPfd{};
                        drainPfd.fd = clientSocket;
                        drainPfd.events = POLLIN;
                        int drainReady = ::poll(&drainPfd, 1, waitMs);
                        if (drainReady < 0) {
                            if (errno == EINTR) continue;
                            break;
                        }
                        if (drainReady == 0) break;
                        ssize_t drained = socketRecv(clientSocket, drainBuffer, sizeof(drainBuffer));
                        if (drained <= 0) {
                            if (drained < 0 && errno == EINTR) continue;
                            break;
                        }
                    }
                    ::close(clientSocket);
                    continue;
                }
                auto connection = std::make_shared<ClientConnection>();
                connection->fd = clientSocket;
                if (!scheduleIdle(connection)) {
                    activeClients_.fetch_sub(1);
                    rejectedRequests_.fetch_add(1);
                    closeConnection(*connection);
                    clientsCv_.notify_all();
                }
                continue;
            }
            std::shared_ptr<ClientConnection> connection;
            {
                std::lock_guard<std::mutex> lock(idleMutex_);
                if (fd >= 0) {
                    const size_t slot = static_cast<size_t>(fd);
                    if (slot < idleSlots_.size() && idleSlots_[slot]) {
                        connection = std::move(idleSlots_[slot]);
                        if (idleSlotCount_ > 0) --idleSlotCount_;
                    }
                }
            }
            if (!connection) continue;
            disarmFd(fd);
            if (!enqueueConnection(std::move(connection))) {
                activeClients_.fetch_sub(1);
                rejectedRequests_.fetch_add(1);
                clientsCv_.notify_all();
            }
        }
    }
    epollFd_.store(-1, std::memory_order_release);
    ::close(epfd);
    nevaarize::releaseThreadGC();
#else
    while (running_.load()) {}
    nevaarize::releaseThreadGC();
#endif
}

void HTTPServer::run() {
    if (serverThread_.joinable()) {
        serverThread_.join();
        return;
    }
    if (!running_.load() && serverSocket_.load() < 0) {
        bindAndListen();
    }
    acceptLoop();
}

bool HTTPServer::startAsync() {
    if (running_.load() && serverThread_.joinable()) {
        return true;
    }
    if (serverSocket_.load() < 0) {
        bindAndListen();
    }
    serverThread_ = std::thread(&HTTPServer::acceptLoop, this);
    return true;
}

void HTTPServer::stop() {
    running_.store(false);
    wakePoller();
#ifdef __linux__
    int sock = serverSocket_.exchange(-1, std::memory_order_acq_rel);
    if (sock >= 0) {
        ::shutdown(sock, SHUT_RDWR);
    }
#else
    int sock = -1;
#endif
    if (serverThread_.joinable()) {
        serverThread_.join();
    }
#ifdef __linux__
    if (sock >= 0) {
        ::close(sock);
    }
#endif
    std::vector<std::shared_ptr<ClientConnection>> idleToClose;
    {
        std::lock_guard<std::mutex> lock(idleMutex_);
        idleToClose.swap(idleSlots_);
        idleSlotCount_ = 0;
    }
    bool closedAnyIdle = false;
    for (auto& conn : idleToClose) {
        if (!conn) continue;
        closedAnyIdle = true;
        activeClients_.fetch_sub(1);
        closeConnection(*conn);
    }
    if (closedAnyIdle) clientsCv_.notify_all();
    {
        std::unique_lock<std::mutex> lock(clientsMutex_);
        clientsCv_.wait(lock, [this]() { return activeClients_.load() == 0; });
    }
    stopWorkers();
    if (wakePipeRead_ >= 0) { ::close(wakePipeRead_); wakePipeRead_ = -1; }
    if (wakePipeWrite_ >= 0) { ::close(wakePipeWrite_); wakePipeWrite_ = -1; }
}

// JSON utilities
namespace JSON {

std::unordered_map<std::string, std::string> parse(const std::string& json) {
    std::unordered_map<std::string, std::string> result;

    // Simple JSON parser (handles flat objects only)
    size_t pos = json.find('{');
    if (pos == std::string::npos) return result;

    std::string content = json.substr(pos + 1);
    pos = content.rfind('}');
    if (pos != std::string::npos) {
        content = content.substr(0, pos);
    }

    // Parse key-value pairs
    size_t i = 0;
    while (i < content.size()) {
        // Skip whitespace
        while (i < content.size() && (content[i] == ' ' || content[i] == '\n' || content[i] == '\t')) ++i;

        // Find key
        if (i >= content.size() || content[i] != '"') break;
        ++i;
        size_t keyStart = i;
        while (i < content.size() && content[i] != '"') ++i;
        std::string key = content.substr(keyStart, i - keyStart);
        ++i;

        // Skip colon
        while (i < content.size() && content[i] != ':') ++i;
        ++i;
        while (i < content.size() && content[i] == ' ') ++i;

        // Find value
        std::string value;
        if (i < content.size() && content[i] == '"') {
            ++i;
            size_t valStart = i;
            while (i < content.size() && content[i] != '"') ++i;
            value = content.substr(valStart, i - valStart);
            ++i;
        } else if (i < content.size() && content[i] == '[') {
            // Array - capture as string
            size_t valStart = i;
            int depth = 1;
            ++i;
            while (i < content.size() && depth > 0) {
                if (content[i] == '[') ++depth;
                else if (content[i] == ']') --depth;
                ++i;
            }
            value = content.substr(valStart, i - valStart);
        } else {
            // Number or boolean
            size_t valStart = i;
            while (i < content.size() && content[i] != ',' && content[i] != '}') ++i;
            value = content.substr(valStart, i - valStart);
            // Trim
            while (!value.empty() && (value.back() == ' ' || value.back() == '\n')) {
                value.pop_back();
            }
        }

        result[key] = value;

        // Skip comma
        while (i < content.size() && content[i] != ',') ++i;
        ++i;
    }

    return result;
}

std::string stringify(const std::unordered_map<std::string, std::string>& obj) {
    std::string out = "{";

    bool first = true;
    for (const auto& [key, value] : obj) {
        if (!first) out += ", ";
        first = false;
        out += "\"";
        out += key;
        out += "\": ";

        // Check if value looks like a number
        bool isNumber = !value.empty() && (nevaarize::ascii::isDigit(value[0]) || value[0] == '-');
        if (value == "true" || value == "false" || value == "null" || isNumber) {
            out += value;
        } else {
            out += "\"";
            out += value;
            out += "\"";
        }
    }

    out += "}";
    return out;
}

std::string object(std::initializer_list<std::pair<std::string, std::string>> pairs) {
    std::unordered_map<std::string, std::string> obj;
    for (const auto& p : pairs) {
        obj[p.first] = p.second;
    }
    return stringify(obj);
}

} // namespace JSON

} // namespace nevaarize
