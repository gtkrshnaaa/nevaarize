/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * HTTP.cpp - HTTP Server Implementation
 *
 * Simple HTTP/1.1 server for model serving.
 */

#include "http.hpp"
#include "runtime_policy.hpp"
#include "threadPool.hpp"
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>
#include <thread>
#include <vector>

#ifdef __linux__
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <poll.h>
#endif

namespace nevaarize {

// HTTPResponse implementation
void HTTPResponse::setJSON(const std::string& json) {
    body = json;
    headers["Content-Type"] = "application/json";
}

void HTTPResponse::setText(const std::string& text) {
    body = text;
    headers["Content-Type"] = "text/plain";
}

void HTTPResponse::setStatus(int code, const std::string& text) {
    statusCode = code;
    if (!text.empty()) {
        statusText = text;
    } else {
        switch (code) {
            case 200: statusText = "OK"; break;
            case 201: statusText = "Created"; break;
            case 400: statusText = "Bad Request"; break;
            case 404: statusText = "Not Found"; break;
            case 500: statusText = "Internal Server Error"; break;
            default: statusText = "Unknown"; break;
        }
    }
}

std::string HTTPResponse::build() const {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << statusCode << " " << statusText << "\r\n";
    
    for (const auto& [key, value] : headers) {
        oss << key << ": " << value << "\r\n";
    }
    
    oss << "Content-Length: " << body.size() << "\r\n";
    oss << "Connection: close\r\n";
    oss << "\r\n";
    oss << body;
    
    return oss.str();
}

// HTTPServer implementation
HTTPServer::HTTPServer(int port)
    : port_(port)
    , serverSocket_(-1)
    , running_(false) {}

HTTPServer::~HTTPServer() {
    stop();
}

void HTTPServer::get(const std::string& path, HTTPHandler handler) {
    registerRoute("GET", path, std::move(handler));
}

void HTTPServer::post(const std::string& path, HTTPHandler handler) {
    registerRoute("POST", path, std::move(handler));
}

void HTTPServer::registerRoute(const std::string& method, const std::string& path, HTTPHandler handler) {
    std::string upperMethod = method.empty() ? "GET" : method;
    for (char& ch : upperMethod) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    std::string normalizedPath = path.empty() ? "/" : path;
    std::lock_guard<std::mutex> lock(routesMutex_);
    routes_[upperMethod][normalizedPath] = std::move(handler);
}

HTTPRequest HTTPServer::parseRequest(const std::string& raw) {
    HTTPRequest req;
    size_t headerEnd = raw.find("\r\n\r\n");
    std::string headerBlock = headerEnd == std::string::npos ? raw : raw.substr(0, headerEnd);
    std::istringstream stream(headerBlock);
    std::string line;
    if (!std::getline(stream, line)) return req;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    {
        auto firstSpace = line.find(' ');
        auto secondSpace = firstSpace == std::string::npos ? std::string::npos : line.find(' ', firstSpace + 1);
        if (firstSpace != std::string::npos) {
            req.method = line.substr(0, firstSpace);
            req.path = secondSpace == std::string::npos
                ? line.substr(firstSpace + 1)
                : line.substr(firstSpace + 1, secondSpace - firstSpace - 1);
        }
    }

    auto queryPos = req.path.find('?');
    if (queryPos != std::string::npos) {
        std::string queryStr = req.path.substr(queryPos + 1);
        req.path = req.path.substr(0, queryPos);
        std::istringstream queryStream(queryStr);
        std::string pair;
        while (std::getline(queryStream, pair, '&')) {
            auto eqPos = pair.find('=');
            if (eqPos != std::string::npos) req.query[pair.substr(0, eqPos)] = pair.substr(eqPos + 1);
            else if (!pair.empty()) req.query[pair] = "";
        }
    }

    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) break;
        auto colonPos = line.find(':');
        if (colonPos != std::string::npos) {
            std::string key = line.substr(0, colonPos);
            std::string value = line.substr(colonPos + 1);
            while (!value.empty() && (value[0] == ' ' || value[0] == '\t')) value.erase(value.begin());
            while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
            req.headers[key] = value;
        }
    }
    if (headerEnd != std::string::npos) {
        req.body = raw.substr(headerEnd + 4);
    }
    return req;
}

namespace {

enum class ChunkDecodeResult {
    Complete,
    Incomplete,
    Invalid
};

ChunkDecodeResult decodeChunkedBody(const std::string& raw, std::string& decoded) {
    decoded.clear();
    size_t pos = 0;
    while (true) {
        size_t lineEnd = raw.find("\r\n", pos);
        if (lineEnd == std::string::npos) return ChunkDecodeResult::Incomplete;
        std::string sizeToken = raw.substr(pos, lineEnd - pos);
        auto semi = sizeToken.find(';');
        if (semi != std::string::npos) sizeToken = sizeToken.substr(0, semi);
        if (sizeToken.empty()) return ChunkDecodeResult::Invalid;
        size_t chunkSize = 0;
        for (char c : sizeToken) {
            if (c == ' ' || c == '\t') continue;
            size_t digit;
            if (c >= '0' && c <= '9') digit = static_cast<size_t>(c - '0');
            else if (c >= 'a' && c <= 'f') digit = static_cast<size_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') digit = static_cast<size_t>(c - 'A' + 10);
            else return ChunkDecodeResult::Invalid;
            if (chunkSize > (std::numeric_limits<size_t>::max() - digit) / 16) return ChunkDecodeResult::Invalid;
            chunkSize = chunkSize * 16 + digit;
        }
        size_t dataStart = lineEnd + 2;
        if (chunkSize == 0) {
            if (raw.size() < dataStart + 2) return ChunkDecodeResult::Incomplete;
            if (raw.compare(dataStart, 2, "\r\n") == 0) return ChunkDecodeResult::Complete;
            size_t end = raw.find("\r\n\r\n", dataStart);
            return end == std::string::npos ? ChunkDecodeResult::Incomplete : ChunkDecodeResult::Complete;
        }
        if (raw.size() < dataStart + chunkSize + 2) return ChunkDecodeResult::Incomplete;
        if (raw.compare(dataStart + chunkSize, 2, "\r\n") != 0) return ChunkDecodeResult::Invalid;
        decoded.append(raw, dataStart, chunkSize);
        pos = dataStart + chunkSize + 2;
    }
}

void sendRawResponse(int clientSocket, int status, const std::string& statusText, const std::string& body) {
    HTTPResponse res;
    res.setStatus(status, statusText);
    res.setText(body);
    std::string response = res.build();
    size_t sent = 0;
    while (sent < response.size()) {
        ssize_t n = send(clientSocket, response.data() + sent, response.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
}

} // namespace

void HTTPServer::handleClient(int clientSocket) {
#ifdef __linux__
    activeClients_.fetch_add(1);
    struct ActiveClientGuard {
        std::atomic<int>* counter;
        std::condition_variable* cv;
        ~ActiveClientGuard() {
            counter->fetch_sub(1);
            cv->notify_all();
        }
    } activeGuard{&activeClients_, &clientsCv_};
    std::string rawRequest;
    char buffer[8192];
    size_t headerEnd = std::string::npos;
    size_t contentLength = 0;
    bool chunked = false;
    bool invalidRequest = false;
    int errorStatus = 0;
    std::string decodedBody;
    size_t headerLimit = nevaarize::parseSizeEnv("NEVAARIZE_HTTP_MAX_HEADER_BYTES", 0);
    size_t bodyLimit = nevaarize::parseSizeEnv("NEVAARIZE_HTTP_MAX_BODY_BYTES", 0);

    while (true) {
        if (headerEnd == std::string::npos) {
            headerEnd = rawRequest.find("\r\n\r\n");
            if (headerEnd == std::string::npos && headerLimit != 0 && rawRequest.size() > headerLimit) {
                invalidRequest = true;
                errorStatus = 431;
                break;
            }
            if (headerEnd != std::string::npos) {
                if (headerLimit != 0 && headerEnd + 4 > headerLimit) {
                    invalidRequest = true;
                    errorStatus = 431;
                    break;
                }
                std::string headersPart = rawRequest.substr(0, headerEnd);
                std::istringstream hss(headersPart);
                std::string hline;
                while (std::getline(hss, hline)) {
                    if (!hline.empty() && hline.back() == '\r') hline.pop_back();
                    auto colon = hline.find(':');
                    if (colon == std::string::npos) continue;
                    std::string key = hline.substr(0, colon);
                    for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    std::string value = hline.substr(colon + 1);
                    while (!value.empty() && (value[0] == ' ' || value[0] == '\t')) value.erase(value.begin());
                    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
                    if (key == "content-length") {
                        char* endPtr = nullptr;
                        unsigned long long parsed = std::strtoull(value.c_str(), &endPtr, 10);
                        if (endPtr == value.c_str() || *endPtr != '\0') {
                            invalidRequest = true;
                            errorStatus = 400;
                            break;
                        }
                        contentLength = static_cast<size_t>(parsed);
                    } else if (key == "transfer-encoding") {
                        std::string lower = value;
                        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                        if (lower.find("chunked") != std::string::npos) chunked = true;
                    }
                }
                if (invalidRequest) break;
                if (bodyLimit != 0 && contentLength > bodyLimit) {
                    invalidRequest = true;
                    errorStatus = 413;
                    break;
                }
            }
        }
        bool complete = false;
        if (headerEnd != std::string::npos) {
            std::string bodyRaw = rawRequest.substr(headerEnd + 4);
            if (chunked) {
                auto result = decodeChunkedBody(bodyRaw, decodedBody);
                if (result == ChunkDecodeResult::Invalid) { invalidRequest = true; errorStatus = 400; break; }
                if (result == ChunkDecodeResult::Complete) complete = true;
                if (bodyLimit != 0 && decodedBody.size() > bodyLimit) {
                    invalidRequest = true;
                    errorStatus = 413;
                    break;
                }
            } else {
                if (bodyRaw.size() >= contentLength) {
                    decodedBody = bodyRaw.substr(0, contentLength);
                    complete = true;
                }
            }
        }
        if (complete) break;
        ssize_t bytesRead = recv(clientSocket, buffer, sizeof(buffer), 0);
        if (bytesRead <= 0) break;
        rawRequest.append(buffer, static_cast<size_t>(bytesRead));
        if (headerEnd != std::string::npos && !chunked && bodyLimit != 0 &&
            rawRequest.size() > headerEnd + 4 + bodyLimit) {
            invalidRequest = true;
            errorStatus = 413;
            break;
        }
    }

    if (invalidRequest) {
        const char* statusText = errorStatus == 413 ? "Payload Too Large" :
                                 errorStatus == 431 ? "Request Header Fields Too Large" : "Bad Request";
        sendRawResponse(clientSocket, errorStatus, statusText, "request rejected");
        close(clientSocket);
        return;
    }
    if (headerEnd == std::string::npos || rawRequest.empty()) {
        close(clientSocket);
        return;
    }

    HTTPRequest req = parseRequest(rawRequest.substr(0, headerEnd + 4));
    req.body = std::move(decodedBody);
    HTTPResponse res;
    HTTPHandler handler;
    {
        std::lock_guard<std::mutex> lock(routesMutex_);
        auto methodIt = routes_.find(req.method);
        if (methodIt != routes_.end()) {
            auto pathIt = methodIt->second.find(req.path);
            if (pathIt != methodIt->second.end()) handler = pathIt->second;
        }
    }

    if (handler) {
        try {
            res = handler(req);
        } catch (const std::exception& e) {
            res.setStatus(500);
            res.setJSON("{\"error\": \"" + std::string(e.what()) + "\"}");
        }
    } else {
        res.setStatus(404);
        res.setJSON("{\"error\": \"Not Found\"}");
    }

    std::string response = res.build();
    size_t sent = 0;
    while (sent < response.size()) {
        ssize_t n = send(clientSocket, response.data() + sent, response.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
    close(clientSocket);
#endif
}

bool HTTPServer::bindAndListen() {
#ifdef __linux__
    if (port_ < 0 || port_ > 65535) {
        throw std::runtime_error("Invalid HTTP server port: " + std::to_string(port_));
    }
    if (serverSocket_ >= 0) {
        return true;
    }

    serverSocket_ = socket(AF_INET, SOCK_STREAM, 0);
    if (serverSocket_ < 0) {
        throw std::runtime_error("Failed to create HTTP server socket");
    }

    int opt = 1;
    setsockopt(serverSocket_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(static_cast<uint16_t>(port_));

    if (bind(serverSocket_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        int errPort = port_;
        close(serverSocket_);
        serverSocket_ = -1;
        throw std::runtime_error("Failed to bind HTTP server to port " + std::to_string(errPort));
    }

    if (port_ == 0) {
        sockaddr_in boundAddr{};
        socklen_t boundLen = sizeof(boundAddr);
        if (getsockname(serverSocket_, reinterpret_cast<sockaddr*>(&boundAddr), &boundLen) == 0) {
            port_ = static_cast<int>(ntohs(boundAddr.sin_port));
        }
    }

    if (listen(serverSocket_, 128) < 0) {
        close(serverSocket_);
        serverSocket_ = -1;
        throw std::runtime_error("Failed to listen on HTTP server socket");
    }

    running_.store(true);
    return true;
#else
    throw std::runtime_error("HTTP server only supported on Linux");
#endif
}

void HTTPServer::acceptLoop() {
#ifdef __linux__
    while (running_.load()) {
        int sock = serverSocket_;
        if (sock < 0) break;
        struct pollfd pfd{};
        pfd.fd = sock;
        pfd.events = POLLIN;
        int ready = poll(&pfd, 1, 50);
        if (ready <= 0) continue;
        if (!running_.load()) break;

        sockaddr_in clientAddr{};
        socklen_t clientLen = sizeof(clientAddr);
        int clientSocket = accept4(sock, reinterpret_cast<sockaddr*>(&clientAddr), &clientLen, SOCK_CLOEXEC);
        if (clientSocket >= 0) {
            try {
                nevaarize::ThreadPool::instance().submit([this, clientSocket]() {
                    try {
                        handleClient(clientSocket);
                    } catch (...) {
                        ::close(clientSocket);
                    }
                });
            } catch (...) {
                ::close(clientSocket);
            }
        }
    }
#endif
}

void HTTPServer::run() {
    if (serverThread_.joinable()) {
        serverThread_.join();
        return;
    }
    if (!running_.load() && serverSocket_ < 0) {
        bindAndListen();
    }
    acceptLoop();
}

bool HTTPServer::startAsync() {
    if (running_.load() && serverThread_.joinable()) {
        return true;
    }
    if (serverSocket_ < 0) {
        bindAndListen();
    }
    serverThread_ = std::thread(&HTTPServer::acceptLoop, this);
    return true;
}

void HTTPServer::stop() {
    running_.store(false);
#ifdef __linux__
    int sock = serverSocket_;
    if (sock >= 0) {
        serverSocket_ = -1;
        shutdown(sock, SHUT_RDWR);
        close(sock);
    }
#endif
    if (serverThread_.joinable()) {
        serverThread_.join();
    }
    std::unique_lock<std::mutex> lock(clientsMutex_);
    clientsCv_.wait(lock, [this]() { return activeClients_.load() == 0; });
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
        if (content[i] == '"') {
            ++i;
            size_t valStart = i;
            while (i < content.size() && content[i] != '"') ++i;
            value = content.substr(valStart, i - valStart);
            ++i;
        } else if (content[i] == '[') {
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
    std::ostringstream oss;
    oss << "{";
    
    bool first = true;
    for (const auto& [key, value] : obj) {
        if (!first) oss << ", ";
        first = false;
        oss << "\"" << key << "\": ";
        
        // Check if value looks like a number
        bool isNumber = !value.empty() && (std::isdigit(value[0]) || value[0] == '-');
        if (value == "true" || value == "false" || value == "null" || isNumber) {
            oss << value;
        } else {
            oss << "\"" << value << "\"";
        }
    }
    
    oss << "}";
    return oss.str();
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
