#include "views.hpp"
#include "runtime_policy.hpp"

#include <limits>

namespace nevaarize {
namespace stdlib {

namespace {
bool viewHandleLimitReached(size_t count) {
    size_t limit = nevaarize::maxHandleLimit();
    return limit != 0 && count >= limit;
}
} // namespace

TextViewManager& TextViewManager::instance() {
    static TextViewManager manager;
    return manager;
}

int64_t TextViewManager::root(const std::string& text) {
    std::lock_guard<std::mutex> lock(mutex);
    if (viewHandleLimitReached(views.size())) return -1;
    int64_t handle = nextHandle++;
    View view;
    view.parent = std::make_shared<const std::string>(text);
    view.offset = 0;
    view.length = text.size();
    views.emplace(handle, std::move(view));
    return handle;
}

int64_t TextViewManager::slice(int64_t handle, int64_t start, int64_t length) {
    if (start < 0 || length < 0) return -1;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = views.find(handle);
    if (it == views.end()) return -1;
    size_t off = static_cast<size_t>(start);
    size_t len = static_cast<size_t>(length);
    if (off > it->second.length || len > it->second.length - off) return -1;
    if (viewHandleLimitReached(views.size())) return -1;
    int64_t newHandle = nextHandle++;
    View child;
    child.parent = it->second.parent;
    child.offset = it->second.offset + off;
    child.length = len;
    views.emplace(newHandle, std::move(child));
    return newHandle;
}

int64_t TextViewManager::length(int64_t handle) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = views.find(handle);
    if (it == views.end()) return -1;
    return static_cast<int64_t>(it->second.length);
}

int64_t TextViewManager::byteAt(int64_t handle, int64_t index) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = views.find(handle);
    if (it == views.end()) return -1;
    if (index < 0 || static_cast<size_t>(index) >= it->second.length) return -1;
    const std::string& parent = *it->second.parent;
    return static_cast<int64_t>(static_cast<unsigned char>(parent[it->second.offset + static_cast<size_t>(index)]));
}

bool TextViewManager::materialize(int64_t handle, std::string& out) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = views.find(handle);
    if (it == views.end()) {
        out.clear();
        return false;
    }
    out = it->second.parent->substr(it->second.offset, it->second.length);
    return true;
}

int64_t TextViewManager::release(int64_t handle) {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = views.find(handle);
    if (it == views.end()) return 0;
    views.erase(it);
    return 1;
}

int64_t TextViewManager::activeCount() const {
    std::lock_guard<std::mutex> lock(mutex);
    return static_cast<int64_t>(views.size());
}

} // namespace stdlib
} // namespace nevaarize
