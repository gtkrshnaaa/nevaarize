#ifndef NEVAARIZE_STDLIB_HTTP_TRANSPORT_HPP
#define NEVAARIZE_STDLIB_HTTP_TRANSPORT_HPP

#include <cstdint>
#include <string>

namespace nevaarize {
namespace stdlib {

int64_t httpTlsConnect(const std::string& host, int64_t port, const std::string& caFile,
                       const std::string& serverName, const std::string& alpnCsv);
int64_t httpTlsListen(int64_t port, const std::string& certFile, const std::string& keyFile,
                      const std::string& alpnCsv, const std::string& bindAddr);
int64_t httpTlsAccept(int64_t serverHandle);
std::string httpTlsRead(int64_t handle, int64_t maxBytes);
int64_t httpTlsWrite(int64_t handle, const std::string& data);
int64_t httpTlsClose(int64_t handle);
std::string httpTlsAlpn(int64_t handle);
std::string httpTlsLastError();

} // namespace stdlib
} // namespace nevaarize

#endif
