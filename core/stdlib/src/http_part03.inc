    bool haveContentLength = false;
    bool haveTransferEncoding = false;
    bool chunked = false;
    bool haveHost = false;
    size_t contentLength = 0;
    size_t headerCount = 0;
    bool headersComplete = false;
    while (cursor < rawSize) {
        if (cursor + 1 < rawSize && rawData[cursor] == '\r' && rawData[cursor + 1] == '\n') {
            bodyStartOut = cursor + 2;
            headersComplete = true;
            break;
        }
        size_t lineStart = cursor;
        size_t lineEndPos = rawSize;
        size_t colonAbs = std::string_view::npos;
        size_t nextCursor = rawSize;
        scanHeaderLine(rawData, rawSize, cursor, lineEndPos, colonAbs, nextCursor);
        size_t lineSize = lineEndPos - lineStart;
        if (lineEndPos == rawSize) {
            return RequestHeadResult::Incomplete;
        }
        cursor = nextCursor;
        const char* line = rawData + lineStart;
        size_t colon = colonAbs == std::string_view::npos
            ? std::string_view::npos : colonAbs - lineStart;
        if (colon == std::string_view::npos || colon == 0) {
            errorStatus = 400;
            return RequestHeadResult::Error;
        }
        std::string_view nameView(line, colon);
        enum class HeaderKind { Unknown, Host, Connection, ContentLength, TransferEncoding, ContentType };
        HeaderKind kind = HeaderKind::Unknown;
        switch (colon) {
            case 4:
                if (equalsLowerAscii<"host">(nameView)) kind = HeaderKind::Host;
                break;
            case 10:
                if (equalsLowerAscii<"connection">(nameView)) kind = HeaderKind::Connection;
                break;
            case 12:
                if (equalsLowerAscii<"content-type">(nameView)) kind = HeaderKind::ContentType;
                break;
            case 14:
                if (equalsLowerAscii<"content-length">(nameView)) kind = HeaderKind::ContentLength;
                break;
            case 17:
                if (equalsLowerAscii<"transfer-encoding">(nameView)) kind = HeaderKind::TransferEncoding;
                break;
            default:
                break;
        }
        if (kind == HeaderKind::Unknown &&
            !isValidTokenRangeFast(line, colon, rawSize - lineStart)) {
            errorStatus = 400;
            return RequestHeadResult::Error;
        }
        size_t valueBegin = colon + 1;
        size_t valueEnd = lineSize;
        if (__builtin_expect(valueBegin < valueEnd, 1)) {
            char first = line[valueBegin];
            if (__builtin_expect(first == ' ', 1)) {
                ++valueBegin;
                if (__builtin_expect(valueBegin < valueEnd, 1)) {
                    char next = line[valueBegin];
                    if (__builtin_expect(next == ' ' || next == '\t', 0)) {
                        do { ++valueBegin; } while (valueBegin < valueEnd &&
                                                       (line[valueBegin] == ' ' || line[valueBegin] == '\t'));
                    }
                }
            } else if (__builtin_expect(first == '\t', 0)) {
                do { ++valueBegin; } while (valueBegin < valueEnd &&
                                               (line[valueBegin] == ' ' || line[valueBegin] == '\t'));
            }
            if (__builtin_expect(valueEnd > valueBegin, 1)) {
                char last = line[valueEnd - 1];
                if (__builtin_expect(last == ' ' || last == '\t', 0)) {
                    do { --valueEnd; } while (valueEnd > valueBegin &&
                                               (line[valueEnd - 1] == ' ' || line[valueEnd - 1] == '\t'));
                }
            }
        }
        if (!isValidHeaderValueRange(line + valueBegin, valueEnd - valueBegin)) {
            errorStatus = 400;
            return RequestHeadResult::Error;
        }
        std::string_view name(line, colon);
        std::string_view value(line + valueBegin, valueEnd - valueBegin);
        size_t nameSize = colon;
        switch (kind) {
            case HeaderKind::Host:
                if (haveHost) {
                    errorStatus = 400;
                    return RequestHeadResult::Error;
                }
                haveHost = true;
                break;
            case HeaderKind::Connection:
                if (containsLowerAsciiToken(value, "close")) head.connectionClose = true;
                if (containsLowerAsciiToken(value, "keep-alive")) head.connectionKeepAlive = true;
                break;
            case HeaderKind::ContentLength: {
                const size_t valueSize = value.size();
                if (valueSize == 0) {
                    errorStatus = 400;
                    return RequestHeadResult::Error;
                }
                size_t parsed = 0;
                if (valueSize <= 18) {
                    for (size_t i = 0; i < valueSize; ++i) {
                        unsigned char ch = static_cast<unsigned char>(value[i]);
                        if (ch < '0' || ch > '9') {
                            errorStatus = 400;
                            return RequestHeadResult::Error;
                        }
                        parsed = parsed * 10 + static_cast<size_t>(ch - '0');
                    }
                } else {
                    for (size_t i = 0; i < valueSize; ++i) {
                        unsigned char ch = static_cast<unsigned char>(value[i]);
                        if (ch < '0' || ch > '9') {
                            errorStatus = 400;
                            return RequestHeadResult::Error;
                        }
                        size_t digit = static_cast<size_t>(ch - '0');
                        if (parsed > (std::numeric_limits<size_t>::max() - digit) / 10) {
                            errorStatus = 400;
                            return RequestHeadResult::Error;
                        }
                        parsed = parsed * 10 + digit;
                    }
                }
                if (haveContentLength && parsed != contentLength) {
                    errorStatus = 400;
                    return RequestHeadResult::Error;
                }
                haveContentLength = true;
                contentLength = parsed;
                break;
            }
            case HeaderKind::TransferEncoding:
                haveTransferEncoding = true;
                if (!equalsLowerAscii<"chunked">(value)) {
                    errorStatus = 400;
                    return RequestHeadResult::Error;
                }
                chunked = true;
                break;
            case HeaderKind::ContentType:
            case HeaderKind::Unknown:
                break;
        }
        if (!storeHeaders) continue;
        char loweredStack[128];
        std::string loweredHeap;
        const char* lowerName = nullptr;
        if (nameSize <= sizeof(loweredStack)) {
            for (size_t i = 0; i < nameSize; ++i) loweredStack[i] = asciiLowerChar(name[i]);
            lowerName = loweredStack;
        } else {
            loweredHeap.resize(nameSize);
            for (size_t i = 0; i < nameSize; ++i) loweredHeap[i] = asciiLowerChar(name[i]);
            lowerName = loweredHeap.data();
        }
        bool updated = false;
        for (size_t idx = 0; idx < headerCount; ++idx) {
            auto& entry = req.headers[idx];
            if (entry.first.size() == nameSize &&
                std::memcmp(entry.first.data(), lowerName, nameSize) == 0) {
                assignStringBytes(entry.second, value.data(), value.size());
                updated = true;
                break;
            }
        }
        if (!updated) {
            if (headerCount < req.headers.size()) {
                auto& entry = req.headers[headerCount];
                assignStringBytes(entry.first, lowerName, nameSize);
                assignStringBytes(entry.second, value.data(), value.size());
            } else {
                req.headers.emplace_back(std::string(lowerName, nameSize),
                                         std::string(value.data(), value.size()));
            }
            ++headerCount;
        }
    }
    if (!headersComplete) return RequestHeadResult::Incomplete;
    if (maxHeaderBytes_ != 0 && bodyStartOut > maxHeaderBytes_) {
        errorStatus = 431;
        return RequestHeadResult::Error;
    }
    if (storeHeaders && req.headers.size() != headerCount) req.headers.resize(headerCount);
    if (haveTransferEncoding && haveContentLength) {
        errorStatus = 400;
        return RequestHeadResult::Error;
    }
    head.chunked = haveTransferEncoding && chunked;
    head.contentLength = contentLength;
    head.keepAlive = head.http11 ? !head.connectionClose : head.connectionKeepAlive;
    if (routeOut.requestFieldMask & 1) {
        assignStringBytes(req.method, methodView.data(), methodView.size());
    }
    if (routeOut.requestFieldMask & 2) {
        assignStringBytes(req.path, pathView.data(), pathView.size());
    }
    size_t queryCount = 0;
    if (queryPos != std::string_view::npos) {
        queryCount = parseQueryInto(target.substr(queryPos + 1), req);
    }
    if (req.query.size() != queryCount) req.query.resize(queryCount);
    return RequestHeadResult::Complete;
}

bool HTTPServer::sendResponseRaw(int clientSocket, const char* response, size_t length,
                                 int64_t timeoutMs) {
    size_t sent = sendAllWithTimeout(clientSocket, response, length, timeoutMs);
    if (sent > 0) {
        if (activeWorkerCounters_) {
            WorkerCounters* counters = activeWorkerCounters_;
            counters->bytesOut.store(counters->bytesOut.load(std::memory_order_relaxed) +
                                     static_cast<int64_t>(sent),
                                     std::memory_order_relaxed);
        } else {
            fallbackBytesOut_.fetch_add(static_cast<int64_t>(sent));
        }
    }
    return sent == length;
}

bool HTTPServer::sendResponse(int clientSocket, const std::string& response, int64_t timeoutMs) {
    return sendResponseRaw(clientSocket, response.data(), response.size(), timeoutMs);
}

void HTTPServer::startWorkers() {
    if (!workerThreads_.empty()) return;
    queueStopping_.store(false, std::memory_order_release);
    queuedCount_.store(0, std::memory_order_release);
    waitingWorkers_.store(0, std::memory_order_release);
    workerCounters_.clear();
    workerCounters_.reserve(workerCount_);
    for (size_t i = 0; i < workerCount_; ++i) {
        workerCounters_.emplace_back(std::make_unique<WorkerCounters>());
    }
    workerThreads_.reserve(workerCount_);
    for (size_t i = 0; i < workerCount_; ++i) {
        workerThreads_.emplace_back([this, i]() { workerLoop(i); });
    }
}

void HTTPServer::stopWorkers() {
    queueStopping_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(waitMutex_);
    }
    waitCv_.notify_all();
    for (auto& worker : workerThreads_) {
        if (worker.joinable()) worker.join();
    }
    workerThreads_.clear();
}

static inline void lockSpin(std::atomic_flag& flag) {
    while (flag.test_and_set(std::memory_order_acquire)) {
#if defined(__x86_64__)
        __builtin_ia32_pause();
#endif
    }
}

void HTTPServer::workerLoop(size_t workerIndex) {
    WorkerCounters* counters = workerCounters_[workerIndex].get();
    activeWorkerCounters_ = counters;
    std::shared_ptr<ClientConnection> connection;
    while (true) {
        if (!connection) {
            bool gotTask = false;
            lockSpin(queueSpin_);
            if (!pendingTasks_.empty()) {
                connection = std::move(pendingTasks_.front());
                pendingTasks_.pop();
                queuedCount_.fetch_sub(1, std::memory_order_release);
                gotTask = true;
            }
            queueSpin_.clear(std::memory_order_release);
            if (!gotTask) {
                std::unique_lock<std::mutex> waitLock(waitMutex_);
                waitingWorkers_.fetch_add(1, std::memory_order_acq_rel);
                lockSpin(queueSpin_);
                if (!pendingTasks_.empty()) {
                    connection = std::move(pendingTasks_.front());
                    pendingTasks_.pop();
                    queuedCount_.fetch_sub(1, std::memory_order_release);
                    gotTask = true;
                }
                queueSpin_.clear(std::memory_order_release);
                if (!gotTask) {
                    waitCv_.wait(waitLock, [this]() {
                        return queueStopping_.load(std::memory_order_acquire) ||
                               queuedCount_.load(std::memory_order_acquire) > 0;
                    });
                }
                waitingWorkers_.fetch_sub(1, std::memory_order_acq_rel);
                if (!gotTask) {
                    if (queueStopping_.load(std::memory_order_acquire) &&
                        queuedCount_.load(std::memory_order_acquire) == 0) {
                        lockSpin(queueSpin_);
                        bool empty = pendingTasks_.empty();
                        queueSpin_.clear(std::memory_order_release);
                        if (empty) {
                            activeWorkerCounters_ = nullptr;
                            nevaarize::releaseThreadGC();
                            return;
                        }
                    }
                    continue;
                }
            }
        }
        int status = 0;
        try {
            status = handleClientRequest(*connection);
        } catch (...) {
            status = 0;
        }
        const bool stillRunning = running_.load(std::memory_order_relaxed);
        if (status == 1 && stillRunning) {
            std::shared_ptr<ClientConnection> next;
            if (requeueAndTake(connection, next)) {
                connection = std::move(next);
                continue;
            }
        } else if (status == 2 && stillRunning) {
            if (scheduleIdle(connection)) {
                connection.reset();
                continue;
            }
        }
        activeClients_.fetch_sub(1);
        closeConnection(*connection);
        clientsCv_.notify_all();
        connection.reset();
    }
}

bool HTTPServer::requeueAndTake(std::shared_ptr<ClientConnection>& finished,
                                std::shared_ptr<ClientConnection>& next) {
    if (queuedCount_.load(std::memory_order_acquire) == 0) {
        if (queueStopping_.load(std::memory_order_acquire) ||
            !running_.load(std::memory_order_acquire)) {
            return false;
        }
        next = std::move(finished);
        return true;
    }
    lockSpin(queueSpin_);
    if (queueStopping_.load(std::memory_order_relaxed) || !running_.load(std::memory_order_relaxed)) {
        queueSpin_.clear(std::memory_order_release);
        return false;
    }
    if (pendingTasks_.empty()) {
        next = std::move(finished);
        queueSpin_.clear(std::memory_order_release);
        return true;
    }
    pendingTasks_.push(std::move(finished));
    next = std::move(pendingTasks_.front());
    pendingTasks_.pop();
    queueSpin_.clear(std::memory_order_release);
    return true;
}

bool HTTPServer::enqueueConnection(std::shared_ptr<ClientConnection> connection) {
    lockSpin(queueSpin_);
    if (queueStopping_.load(std::memory_order_relaxed) || !running_.load(std::memory_order_relaxed)) {
        queueSpin_.clear(std::memory_order_release);
        return false;
    }
    pendingTasks_.emplace(std::move(connection));
    queuedCount_.fetch_add(1, std::memory_order_release);
    queueSpin_.clear(std::memory_order_release);
    if (waitingWorkers_.load(std::memory_order_acquire) > 0) {
        std::lock_guard<std::mutex> lock(waitMutex_);
        waitCv_.notify_one();
    }
    return true;
}

void HTTPServer::wakePoller() {
    if (wakePipeWrite_ < 0) return;
    char signal = 1;
    ssize_t ignored = ::write(wakePipeWrite_, &signal, 1);
    (void)ignored;
}

bool HTTPServer::scheduleIdle(std::shared_ptr<ClientConnection> connection) {
    if (!connection || connection->fd < 0) return false;
    const int fd = connection->fd;
    const int epfd = epollFd_.load(std::memory_order_acquire);
    if (epfd < 0) return false;
    if (connection->rawRequest.empty() && connection->rawRequest.capacity() > 0) {
        std::string().swap(connection->rawRequest);
    }
    {
        std::lock_guard<std::mutex> lock(idleMutex_);
        if (!running_.load() || queueStopping_.load(std::memory_order_acquire)) return false;
        const size_t slot = static_cast<size_t>(fd);
        if (slot >= idleSlots_.size()) {
            idleSlots_.resize(slot + 1);
        }
        if (!idleSlots_[slot]) ++idleSlotCount_;
        idleSlots_[slot] = std::move(connection);
    }
#ifdef __linux__
    epoll_event event{};
    event.events = EPOLLIN | EPOLLRDHUP;
    event.data.fd = fd;
    if (::epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &event) != 0) {
        std::lock_guard<std::mutex> lock(idleMutex_);
        const size_t slot = static_cast<size_t>(fd);
        if (slot < idleSlots_.size() && idleSlots_[slot]) {
            idleSlots_[slot].reset();
            if (idleSlotCount_ > 0) --idleSlotCount_;
        }
        return false;
    }
    return true;
#else
    return false;
#endif
}

void HTTPServer::closeConnection(ClientConnection& conn) {
    if (conn.fd >= 0) {
        ::close(conn.fd);
        conn.fd = -1;
    }
}

int HTTPServer::handleClientRequest(ClientConnection& conn) {
#ifdef __linux__
    const int clientSocket = conn.fd;
    if (clientSocket < 0) return 0;

    auto sendSimple = [&](int status, const char* statusText, const std::string& body) -> bool {
        HTTPResponse res;
        res.setStatus(status, statusText);
        res.setText(body);
        return sendResponse(clientSocket, res.build(false), writeTimeoutMs_);
    };

    char buffer[8192];
    std::string& rawRequest = conn.rawRequest;
    std::string_view requestView;
    bool requestFromRaw = false;
    if (!rawRequest.empty()) {
        requestView = rawRequest;
        requestFromRaw = true;
    }
    thread_local RawResponseBuffer responseBuffer;
    thread_local HTTPRequest req;
    BodyByteReservation bodyReservation(activeBodyBytes_);
    size_t maxBodyBytes = nevaarize::httpMaxBodyBytesLimit();
    HTTPRequestHead head;
    size_t bodyStart = 0;
    req.body.clear();
    bool headersParsed = false;
    bool invalidRequest = false;
    bool timedOut = false;
    int errorStatus = 0;
    size_t contentLength = 0;
    bool chunked = false;
    size_t chunkConsumed = 0;
    ResolvedRoute route;
    const bool firstRequest = (conn.requestsServed == 0);
    int64_t requestDeadline = 0;

    while (true) {
        if (!headersParsed && !requestView.empty()) {
            RequestHeadResult headResult = parseRequestHead(
                requestView, req, head, errorStatus, route, bodyStart);
            if (headResult == RequestHeadResult::Error) {
                invalidRequest = true;
                break;
            }
            if (headResult == RequestHeadResult::Complete) {
                maxBodyBytes = nevaarize::httpMaxBodyBytesLimit();
                if (maxBodyBytes != 0 && head.contentLength > maxBodyBytes) {
                    invalidRequest = true;
                    errorStatus = 413;
                    break;
                }
                if (!head.chunked && head.contentLength > 0 &&
                    !bodyReservation.tryAcquire(head.contentLength)) {
                    invalidRequest = true;
                    errorStatus = 503;
                    break;
                }
                headersParsed = true;
                chunked = head.chunked;
                contentLength = head.contentLength;
            } else if (maxHeaderBytes_ != 0 && requestView.size() > maxHeaderBytes_) {
                invalidRequest = true;
                errorStatus = 431;
                break;
            }
        }
        bool complete = false;
        if (headersParsed) {
            if (chunked) {
                std::string bodyRaw(requestView.data() + bodyStart, requestView.size() - bodyStart);
                std::string decodedBody;
                auto result = decodeChunkedBody(bodyRaw, decodedBody, maxBodyBytes, chunkConsumed);
                if (result == ChunkDecodeResult::Invalid) {
                    invalidRequest = true;
                    errorStatus = 400;
                    break;
                }
                if (result == ChunkDecodeResult::TooLarge) {
                    invalidRequest = true;
                    errorStatus = 413;
                    break;
                }
                if (result == ChunkDecodeResult::Complete) {
                    if (!bodyReservation.tryAcquire(decodedBody.size())) {
                        invalidRequest = true;
                        errorStatus = 503;
                        break;
                    }
                    assignBodyBytes(req.body, decodedBody.data(), decodedBody.size());
                    complete = true;
                }
                if (maxBodyBytes != 0 &&
                    requestView.size() > bodyStart + maxBodyBytes + 64 * 1024) {
                    invalidRequest = true;
                    errorStatus = 413;
                    break;
                }
            } else if (requestView.size() >= bodyStart + contentLength) {
                if (contentLength > 0) {
                    assignBodyBytes(req.body, requestView.data() + bodyStart, contentLength);
                }
                complete = true;
            }
        }
        if (complete) break;

        if (!requestView.empty() && !requestFromRaw) {
            rawRequest.assign(requestView.data(), requestView.size());
            requestView = rawRequest;
            requestFromRaw = true;
        }
        ssize_t bytesRead = socketRecv(clientSocket, buffer, sizeof(buffer));
        if (bytesRead > 0) {
            if (requestView.empty()) {
                requestView = std::string_view(buffer, static_cast<size_t>(bytesRead));
                requestFromRaw = false;
            } else {
                rawRequest.append(buffer, static_cast<size_t>(bytesRead));
                requestView = rawRequest;
            }
            if (activeWorkerCounters_) {
                WorkerCounters* counters = activeWorkerCounters_;
                counters->bytesIn.store(counters->bytesIn.load(std::memory_order_relaxed) +
                                        static_cast<int64_t>(bytesRead),
                                        std::memory_order_relaxed);
            } else {
                fallbackBytesIn_.fetch_add(static_cast<int64_t>(bytesRead));
            }
            continue;
        }
        if (bytesRead == 0) break;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (requestView.empty() && !headersParsed && conn.requestsServed > 0) {
                return 2;
            }
            if (readTimeoutMs_ > 0) {
                if (requestDeadline == 0) requestDeadline = steadyNowMs() + readTimeoutMs_;
                if (steadyNowMs() >= requestDeadline) {
                    timedOut = true;
                    break;
                }
            }
            continue;
        }
        break;
    }

    if (invalidRequest) {
        parseErrorCount_.fetch_add(1);
        rejectedRequests_.fetch_add(1);
        const char* statusText = errorStatus == 413 ? "Payload Too Large" :
                                 errorStatus == 431 ? "Request Header Fields Too Large" :
                                 errorStatus == 503 ? "Service Unavailable" : "Bad Request";
        sendSimple(errorStatus, statusText, "request rejected");
        return 0;
    }
    if (timedOut) {
        if (firstRequest) {
            parseErrorCount_.fetch_add(1);
            rejectedRequests_.fetch_add(1);
            sendSimple(408, "Request Timeout", "request timeout");
        }
        return 0;
    }
    if (requestView.empty() || !headersParsed) {
        return 0;
    }

    size_t consumed = bodyStart + (chunked ? chunkConsumed : contentLength);
    if (consumed > requestView.size()) consumed = requestView.size();
    bool keepAlive = keepAliveMaxRequests_ != 0 && head.keepAlive && running_.load() &&
                     conn.requestsServed + 1 < keepAliveMaxRequests_;
    bool streamedResponse = false;
    auto markRequestCompleted = [&]() {
        if (activeWorkerCounters_) {
            WorkerCounters* counters = activeWorkerCounters_;
            counters->completed.store(counters->completed.load(std::memory_order_relaxed) + 1,
                                      std::memory_order_relaxed);
        } else {
            fallbackCompletedRequests_.fetch_add(1);
        }
    };

    if (route.staticKeepAliveResponse) {
        const std::string& staticResponse = keepAlive
            ? *route.staticKeepAliveResponse : *route.staticCloseResponse;
        markRequestCompleted();
        if (!sendResponse(clientSocket, staticResponse, writeTimeoutMs_)) {
            return 0;
        }
    } else {
        std::shared_ptr<std::vector<HTTPHandler>> middlewares;
        {
            std::lock_guard<std::mutex> lock(routesMutex_);
            middlewares = middlewares_;
        }
        std::string incomingTraceparent;
        for (const auto& entry : req.headers) {
            if (entry.first == "traceparent") {
                incomingTraceparent = entry.second;
                break;
            }
        }
        auto& traceRuntime = nevaarize::stdlib::HarnessRuntime::instance();
        if (!incomingTraceparent.empty()) traceRuntime.traceParent(incomingTraceparent);
        std::string traceSpan = traceRuntime.traceStart("http.request");
        HTTPStreamScope streamScope(clientSocket, writeTimeoutMs_);
        HTTPResponse res = [&]() -> HTTPResponse {
            if (!route.handler) {
                HTTPResponse missing;
                missing.setStatus(404);
                missing.setJSON("{\"error\":\"Not Found\"}");
                return missing;
            }
            try {
                if (middlewares) {
                    for (const auto& middleware : *middlewares) {
                        HTTPResponse handled = middleware(req);
                        if (handled.statusCode == -1) continue;
                        return handled;
                    }
                }
                return (*route.handler)(req);
            } catch (const std::exception& e) {
                handlerErrorCount_.fetch_add(1);
                HTTPResponse failed;
                failed.setStatus(500);
                failed.setJSON("{\"error\":\"" + jsonEscape(e.what() ? e.what() : "Internal Server Error") + "\"}");
                return failed;
            } catch (...) {
                handlerErrorCount_.fetch_add(1);
                HTTPResponse failed;
                failed.setStatus(500);
                failed.setJSON("{\"error\":\"Internal Server Error\"}");
                return failed;
            }
        }();
        if (!traceSpan.empty()) {
            traceRuntime.traceEnd(traceSpan, res.statusCode >= 500 ? "error" : "ok");
        }
        streamedResponse = streamScope.started();

        if (!streamedResponse) {
            size_t responseSize = 0;
            for (;;) {
                char* out = responseBuffer.ensure(responseBuffer.capacity == 0 ? 512 : responseBuffer.capacity);
                responseSize = res.buildIntoRaw(out, responseBuffer.capacity, keepAlive);
                if (responseSize != 0) break;
                responseBuffer.ensure(responseBuffer.capacity * 2);
            }
            markRequestCompleted();
            if (!sendResponseRaw(clientSocket, responseBuffer.data, responseSize, writeTimeoutMs_)) {
                return 0;
            }
        } else {
            markRequestCompleted();
        }
    }
    conn.requestsServed++;
    if (streamedResponse || !keepAlive) return 0;
    if (consumed < requestView.size()) {
        if (requestFromRaw) {
            rawRequest.erase(0, consumed);
        } else {
            rawRequest.assign(requestView.data() + consumed, requestView.size() - consumed);
        }
    } else {
        rawRequest.clear();
    }
    return 1;
#else
    (void)conn;
    return 0;
#endif
}

