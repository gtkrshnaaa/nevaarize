#include "views.hpp"
#include "runtime_policy.hpp"

#include <limits>

namespace nevaarize {
namespace stdlib {

TextViewManager& TextViewManager::instance() {
    static TextViewManager manager;
    return manager;
}

bool TextViewManager::tryAcquireViewSlot() {
    size_t limit = nevaarize::maxHandleLimit();
    if (limit == 0) {
        activeViews.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    int64_t current = activeViews.load(std::memory_order_acquire);
    while (static_cast<size_t>(current) < limit) {
        if (activeViews.compare_exchange_weak(current, current + 1,
                std::memory_order_acq_rel, std::memory_order_acquire)) {
            return true;
        }
    }
    return false;
}

std::mutex& TextViewManager::stripeFor(int64_t handle) const {
    return mutex.forKey(static_cast<uint64_t>(handle));
}

int64_t TextViewManager::root(const std::string& text) {
    if (!tryAcquireViewSlot()) return -1;
    int64_t handle = nextHandle.fetch_add(1, std::memory_order_relaxed);
    View view;
    view.parent = std::make_shared<const std::string>(text);
    view.offset = 0;
    view.length = text.size();
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    views.emplace(handle, std::move(view));
    return handle;
}

int64_t TextViewManager::slice(int64_t handle, int64_t start, int64_t length) {
    if (start < 0 || length < 0) return -1;
    View child;
    size_t off = static_cast<size_t>(start);
    size_t len = static_cast<size_t>(length);
    {
        std::lock_guard<std::mutex> lock(stripeFor(handle));
        auto it = views.find(handle);
        if (it == views.end()) return -1;
        if (off > it->second.length || len > it->second.length - off) return -1;
        child.parent = it->second.parent;
        child.offset = it->second.offset + off;
        child.length = len;
    }
    if (!tryAcquireViewSlot()) return -1;
    int64_t newHandle = nextHandle.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(stripeFor(newHandle));
    views.emplace(newHandle, std::move(child));
    return newHandle;
}

int64_t TextViewManager::length(int64_t handle) const {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = views.find(handle);
    if (it == views.end()) return -1;
    return static_cast<int64_t>(it->second.length);
}

int64_t TextViewManager::byteAt(int64_t handle, int64_t index) const {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = views.find(handle);
    if (it == views.end()) return -1;
    if (index < 0 || static_cast<size_t>(index) >= it->second.length) return -1;
    const std::string& parent = *it->second.parent;
    return static_cast<int64_t>(static_cast<unsigned char>(parent[it->second.offset + static_cast<size_t>(index)]));
}

bool TextViewManager::materialize(int64_t handle, std::string& out) const {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = views.find(handle);
    if (it == views.end()) {
        out.clear();
        return false;
    }
    out = it->second.parent->substr(it->second.offset, it->second.length);
    return true;
}

int64_t TextViewManager::release(int64_t handle) {
    std::lock_guard<std::mutex> lock(stripeFor(handle));
    auto it = views.find(handle);
    if (it == views.end()) return 0;
    views.erase(it);
    activeViews.fetch_sub(1, std::memory_order_release);
    return 1;
}

int64_t TextViewManager::activeCount() const {
    return activeViews.load(std::memory_order_acquire);
}

} // namespace stdlib
} // namespace nevaarize
