#ifndef NEVAARIZE_STDLIB_VIEWS_HPP
#define NEVAARIZE_STDLIB_VIEWS_HPP

#include <cstdint>
#include <atomic>
#include "shardedMutex.hpp"
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace nevaarize {
namespace stdlib {

// Safe zero-copy string views backed by shared immutable text buffers.
class TextViewManager {
public:
    static TextViewManager& instance();

    int64_t root(const std::string& text);
    int64_t slice(int64_t handle, int64_t start, int64_t length);
    int64_t length(int64_t handle) const;
    int64_t byteAt(int64_t handle, int64_t index) const;
    bool materialize(int64_t handle, std::string& out) const;
    int64_t release(int64_t handle);
    int64_t activeCount() const;

private:
    struct View {
        std::shared_ptr<const std::string> parent;
        size_t offset;
        size_t length;
    };

    TextViewManager() = default;

    bool tryAcquireViewSlot();
    std::mutex& stripeFor(int64_t handle) const;

    mutable nevaarize::ShardedMutex mutex;
    std::unordered_map<int64_t, View> views;
    std::atomic<int64_t> nextHandle{1};
    std::atomic<int64_t> activeViews{0};
};

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_VIEWS_HPP
