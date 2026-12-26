#include "crypto_asymmetric.hpp"
#include "dap_expr.hpp"
#include "http2.hpp"
#include "json.hpp"
#include "lsp_protocol.hpp"
#include "tls.hpp"
#include "wal_store.hpp"
#include "websocket.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (!data || size == 0 || size > 8192) return 0;
    std::string input(reinterpret_cast<const char*>(data), size);
    std::vector<std::string> chain{input};
    std::vector<std::string> roots{input};
    std::string error;
    (void)nevaarize::stdlib::x509VerifyChain(chain, roots, "localhost", 1700000000, error);
    nevaarize::stdlib::tlsFuzzInput(input);
    nevaarize::stdlib::http2FuzzInput(input);
    nevaarize::stdlib::websocketFuzzInput(input);
    (void)nevaarize::stdlib::WalStoreRuntime::instance().fuzzValidateLog(input);
    nevaarize::Value evaluated;
    nevaarize::dap::evaluateExpression(input, {}, evaluated, error);
    (void)nevaarize::lsp::buildHoverResult(input, static_cast<int64_t>(size % 8), 0);
    (void)nevaarize::lsp::buildCompletionResult(input, static_cast<int64_t>(size % 8), 0);
    (void)nevaarize::lsp::applyDocumentChange(input, 0, 0, 0, 0, input);
    (void)nevaarize::stdlib::parseJSONString(input);
    return 0;
}
