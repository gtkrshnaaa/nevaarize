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
