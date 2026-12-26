#include "jit_internal.hpp"
#include "http_transport.hpp"
#include "harness.hpp"

#include <cstring>
#include <string>

namespace {

std::string transportString(void* ptr) {
    if (!ptr) return "";
    const char* data = nullptr;
    size_t length = 0;
    jit_extract_string_view(ptr, data, length);
    return std::string(data ? data : "", length);
}

void* allocTransportString(const std::string& value) {
    void* out = jit_try_alloc_string_copy(value.data(), value.size());
    if (!out) jit_raise_runtime_error("Out of memory while allocating transport string");
    return out;
}

} // namespace

extern "C" int64_t jit_http_tls_connect(void* hostPtr, int64_t port, void* caPtr,
                                        void* serverNamePtr, void* alpnPtr) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(
            nevaarize::stdlib::CAP_NET)) {
        jit_raise_runtime_error("Network capability denied");
    }
    return nevaarize::stdlib::httpTlsConnect(transportString(hostPtr), port,
        transportString(caPtr), transportString(serverNamePtr), transportString(alpnPtr));
}

extern "C" int64_t jit_http_tls_listen(int64_t port, void* certPtr, void* keyPtr,
                                       void* alpnPtr, void* bindPtr) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(
            nevaarize::stdlib::CAP_NET)) {
        jit_raise_runtime_error("Network capability denied");
    }
    return nevaarize::stdlib::httpTlsListen(port, transportString(certPtr),
        transportString(keyPtr), transportString(alpnPtr), transportString(bindPtr));
}

extern "C" int64_t jit_http_tls_accept(int64_t serverHandle) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(
            nevaarize::stdlib::CAP_NET)) {
        jit_raise_runtime_error("Network capability denied");
    }
    return nevaarize::stdlib::httpTlsAccept(serverHandle);
}

extern "C" void* jit_http_tls_read(int64_t handle, int64_t maxBytes) {
    JITExecutionGuard guard;
    return allocTransportString(nevaarize::stdlib::httpTlsRead(handle, maxBytes));
}

extern "C" int64_t jit_http_tls_write(int64_t handle, void* dataPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::httpTlsWrite(handle, transportString(dataPtr));
}

extern "C" int64_t jit_http_tls_close(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::httpTlsClose(handle);
}

extern "C" void* jit_http_tls_alpn(int64_t handle) {
    JITExecutionGuard guard;
    return allocTransportString(nevaarize::stdlib::httpTlsAlpn(handle));
}

extern "C" void* jit_http_tls_last_error() {
    JITExecutionGuard guard;
    return allocTransportString(nevaarize::stdlib::httpTlsLastError());
}

#include "http2.hpp"
#include "websocket.hpp"

namespace {
std::string jsonQuoteTransport(const std::string& value) {
    std::string out = "\"";
    static const char* hex = "0123456789abcdef";
    for (unsigned char c : value) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    out += "\\u00";
                    out += hex[c >> 4];
                    out += hex[c & 0xF];
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out += "\"";
    return out;
}
}

extern "C" void* jit_http_h2_get(void* urlPtr, void* caPtr, int64_t timeoutMs) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_raise_runtime_error("Network capability denied");
    }
    nevaarize::stdlib::H2Response res = nevaarize::stdlib::httpH2Get(
        transportString(urlPtr), transportString(caPtr), timeoutMs);
    std::string json = "{\"status\":" + std::to_string(res.status) +
        ",\"body\":" + jsonQuoteTransport(res.body) +
        ",\"protocol\":" + jsonQuoteTransport(res.protocol) +
        ",\"error\":" + jsonQuoteTransport(res.error) + "}";
    return allocTransportString(json);
}

extern "C" int64_t jit_http_h2_serve(int64_t port, void* certPtr, void* keyPtr, void* bodyPtr,
                                     int64_t maxRequests, void* bindPtr) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_raise_runtime_error("Network capability denied");
    }
    return nevaarize::stdlib::httpH2Serve(port, transportString(certPtr), transportString(keyPtr),
        transportString(bodyPtr), maxRequests, transportString(bindPtr));
}

extern "C" void* jit_http_h2_last_error() {
    JITExecutionGuard guard;
    return allocTransportString(nevaarize::stdlib::httpH2LastError());
}

extern "C" int64_t jit_http_ws_client(void* hostPtr, int64_t port, void* pathPtr, int64_t timeoutMs) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_raise_runtime_error("Network capability denied");
    }
    return nevaarize::stdlib::wsClientConnect(transportString(hostPtr), port,
                                              transportString(pathPtr), timeoutMs);
}

extern "C" int64_t jit_http_ws_listen(int64_t port, void* bindPtr, int64_t timeoutMs) {
    JITExecutionGuard guard;
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_NET)) {
        jit_raise_runtime_error("Network capability denied");
    }
    return nevaarize::stdlib::wsListen(port, transportString(bindPtr), timeoutMs);
}

extern "C" int64_t jit_http_ws_accept(int64_t serverHandle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::wsAccept(serverHandle);
}

extern "C" int64_t jit_http_ws_send(int64_t handle, void* dataPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::wsSend(handle, transportString(dataPtr), 1);
}

extern "C" int64_t jit_http_ws_send_binary(int64_t handle, void* dataPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::wsSend(handle, transportString(dataPtr), 2);
}

extern "C" void* jit_http_ws_recv(int64_t handle, int64_t maxBytes) {
    JITExecutionGuard guard;
    return allocTransportString(nevaarize::stdlib::wsRecv(handle, maxBytes));
}

extern "C" int64_t jit_http_ws_ping(int64_t handle, void* dataPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::wsPing(handle, transportString(dataPtr));
}

extern "C" int64_t jit_http_ws_close(int64_t handle, int64_t code, void* reasonPtr) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::wsClose(handle, code, transportString(reasonPtr));
}

extern "C" int64_t jit_http_ws_close_handle(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::wsCloseHandle(handle);
}

extern "C" int64_t jit_http_ws_last_opcode(int64_t handle) {
    JITExecutionGuard guard;
    return nevaarize::stdlib::wsLastOpcode(handle);
}

extern "C" void* jit_http_ws_last_error() {
    JITExecutionGuard guard;
    return allocTransportString(nevaarize::stdlib::wsLastError());
}
