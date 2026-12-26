#ifndef NEVAARIZE_STDLIB_HTTP2_HPP
#define NEVAARIZE_STDLIB_HTTP2_HPP

#include <cstdint>
#include <string>

namespace nevaarize {
namespace stdlib {

struct H2Response {
    int status = 0;
    std::string body;
    std::string protocol = "h2";
    std::string error;
};

H2Response httpH2Get(const std::string& url, const std::string& caFile, int64_t timeoutMs);
int64_t httpH2Serve(int64_t port, const std::string& certFile, const std::string& keyFile,
                    const std::string& body, int64_t maxRequests, const std::string& bindAddr);
std::string httpH2LastError();
void http2FuzzInput(const std::string& data);

} // namespace stdlib
} // namespace nevaarize

#endif
