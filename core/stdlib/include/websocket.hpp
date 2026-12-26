#ifndef NEVAARIZE_STDLIB_WEBSOCKET_HPP
#define NEVAARIZE_STDLIB_WEBSOCKET_HPP

#include <cstdint>
#include <string>

namespace nevaarize {
namespace stdlib {

int64_t wsClientConnect(const std::string& host, int64_t port, const std::string& path,
                        int64_t timeoutMs);
int64_t wsListen(int64_t port, const std::string& bindAddr, int64_t timeoutMs);
int64_t wsAccept(int64_t serverHandle);
int64_t wsSend(int64_t handle, const std::string& data, int64_t opcode);
std::string wsRecv(int64_t handle, int64_t maxBytes);
int64_t wsPing(int64_t handle, const std::string& data);
int64_t wsClose(int64_t handle, int64_t code, const std::string& reason);
int64_t wsCloseHandle(int64_t handle);
int64_t wsLastOpcode(int64_t handle);
std::string wsLastError();
void websocketFuzzInput(const std::string& data);

} // namespace stdlib
} // namespace nevaarize

#endif
