#include "json.hpp"
#include <cstdint>
#include <cstddef>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (!data || size > 65536) {
        return 0;
    }
    std::string input(reinterpret_cast<const char*>(data), size);
    nevaarize::Value parsed = nevaarize::stdlib::parseJSONString(input);
    size_t pointerLength = size < 256 ? size : 256;
    std::string pointerInput(reinterpret_cast<const char*>(data), pointerLength);
    nevaarize::stdlib::jsonPointerGet(parsed, pointerInput);
    nevaarize::Value tokenized = nevaarize::stdlib::tokenizeJSON(input);
    (void)tokenized;
    if (size <= 4096) {
        nevaarize::Value merged = nevaarize::stdlib::jsonMergePatch(parsed, parsed);
        (void)merged;
        nevaarize::Value replaced = nevaarize::stdlib::jsonMergePatch(parsed, nevaarize::Value::nil());
        (void)replaced;
    }

    size_t offset = 0;
    for (int guard = 0; guard < 512; ++guard) {
        nevaarize::Value token = nevaarize::stdlib::scanJSONToken(input, offset);
        if (!token.isMap() || !token.mapVal) break;
        auto nextIt = token.mapVal->entries.find(nevaarize::Value::fromString("next"));
        if (nextIt == token.mapVal->entries.end() || !nextIt->second.isInt()) break;
        int64_t next = nextIt->second.intVal;
        if (next <= static_cast<int64_t>(offset) || next > static_cast<int64_t>(input.size())) break;
        offset = static_cast<size_t>(next);
    }

    int64_t handle = nevaarize::stdlib::jsonStreamCreate();
    if (handle > 0) {
        size_t chunkSize = 1 + (size % 17);
        for (size_t pos = 0; pos < input.size(); pos += chunkSize) {
            std::string chunk = input.substr(pos, chunkSize);
            int64_t status = nevaarize::stdlib::jsonStreamFeed(handle, chunk);
            if (status < 0) break;
        }
        if (nevaarize::stdlib::jsonStreamStatus(handle) == 1) {
            nevaarize::Value streamed = nevaarize::stdlib::jsonStreamValue(handle);
            (void)streamed;
        }
        nevaarize::stdlib::jsonStreamFree(handle);
    }
    return 0;
}
