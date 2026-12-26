#include "wal_store.hpp"
#include "crypto.hpp"
#include "harness.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace nevaarize {
namespace stdlib {
namespace {

struct WalTraceScope {
    std::string span;
    explicit WalTraceScope(const char* name)
        : span(HarnessRuntime::instance().traceStart(name)) {}
    ~WalTraceScope() {
        if (!span.empty()) HarnessRuntime::instance().traceEnd(span, "ok");
    }
};

constexpr uint32_t kRecordMagic = 0x4E564157u;
constexpr size_t kHeaderBytes = 29;
constexpr size_t kMaxKey = 512;
constexpr size_t kMaxValue = 1024 * 1024;
constexpr size_t kMaxEntries = 100000;
constexpr size_t kMaxFileBytes = 64 * 1024 * 1024;
constexpr int64_t kMaxTtlMs = 10LL * 365 * 24 * 3600 * 1000;
constexpr int64_t kMaxVisibilityMs = 24LL * 3600 * 1000;

enum : uint8_t {
    kOpCacheSet = 1,
    kOpCacheDelete = 2,
    kOpSessionSet = 3,
    kOpSessionDelete = 4,
    kOpQueuePush = 5,
    kOpQueueAck = 6,
    kOpQueueNack = 7,
    kOpQueueClaim = 8
};

struct CacheEntry {
    std::string value;
    int64_t expiresAtMs = 0;
};

struct QueueEntry {
    int64_t id = 0;
    std::string queue;
    std::string payload;
    int64_t visibleAtMs = 0;
    int64_t attempts = 0;
};

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

void appendU32(std::string& out, uint32_t value) {
    out.push_back(static_cast<char>((value >> 24) & 0xff));
    out.push_back(static_cast<char>((value >> 16) & 0xff));
    out.push_back(static_cast<char>((value >> 8) & 0xff));
    out.push_back(static_cast<char>(value & 0xff));
}

void appendI64(std::string& out, int64_t value) {
    uint64_t u = static_cast<uint64_t>(value);
    for (int shift = 56; shift >= 0; shift -= 8) {
        out.push_back(static_cast<char>((u >> shift) & 0xff));
    }
}

uint32_t readU32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

int64_t readI64(const uint8_t* p) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) value = (value << 8) | p[i];
    return static_cast<int64_t>(value);
}

uint32_t crc32(const char* data, size_t length) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < length; ++i) {
        crc = table[(crc ^ static_cast<uint8_t>(data[i])) & 0xffu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

bool writeAllFd(int fd, const char* data, size_t length) {
    size_t written = 0;
    while (written < length) {
        ssize_t n = ::write(fd, data + written, length - written);
        if (n > 0) { written += static_cast<size_t>(n); continue; }
        if (n < 0 && errno == EINTR) continue;
        return false;
    }
    return true;
}

bool ensureDirectory(const std::string& dir) {
    if (dir.empty() || dir.size() > 2048) return false;
    std::string current;
    size_t pos = 0;
    if (dir[0] == '/') { current = "/"; pos = 1; }
    while (pos <= dir.size()) {
        size_t slash = dir.find('/', pos);
        std::string part = dir.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        if (!part.empty()) {
            if (!current.empty() && current.back() != '/') current.push_back('/');
            current += part;
            if (::mkdir(current.c_str(), 0700) != 0 && errno != EEXIST) return false;
        }
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    struct stat st{};
    return ::stat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string serializeRecord(uint8_t op, const std::string& key, const std::string& value,
                            int64_t id, int64_t extra) {
    std::string record;
    record.reserve(kHeaderBytes + key.size() + value.size());
    appendU32(record, kRecordMagic);
    record.push_back(static_cast<char>(op));
    appendU32(record, static_cast<uint32_t>(key.size()));
    appendU32(record, static_cast<uint32_t>(value.size()));
    appendI64(record, id);
    appendI64(record, extra);
    record += key;
    record += value;
    uint32_t crc = crc32(record.data(), record.size());
    appendU32(record, crc);
    return record;
}

struct DecodedRecord {
    uint8_t op = 0;
    std::string key;
    std::string value;
    int64_t id = 0;
    int64_t extra = 0;
};

bool decodeRecord(const std::string& data, size_t offset, size_t& consumed, DecodedRecord& out) {
    if (data.size() - offset < kHeaderBytes + 4) return false;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data.data() + offset);
    if (readU32(p) != kRecordMagic) return false;
    uint8_t op = p[4];
    uint32_t keyLen = readU32(p + 5);
    uint32_t valLen = readU32(p + 9);
    int64_t id = readI64(p + 13);
    int64_t extra = readI64(p + 21);
    if (keyLen > kMaxKey || valLen > kMaxValue ||
        static_cast<size_t>(keyLen) + valLen + kHeaderBytes + 4 > data.size() - offset) return false;
    size_t payloadSize = kHeaderBytes + keyLen + valLen;
    uint32_t expectedCrc = readU32(p + payloadSize);
    uint32_t actualCrc = crc32(data.data() + offset, payloadSize);
    if (expectedCrc != actualCrc) {
        consumed = 0;
        return false;
    }
    out.op = op;
    out.key.assign(data.data() + offset + kHeaderBytes, keyLen);
    out.value.assign(data.data() + offset + kHeaderBytes + keyLen, valLen);
    out.id = id;
    out.extra = extra;
    consumed = payloadSize + 4;
    return true;
}

} // namespace

struct WalStoreRuntime::Impl {
    std::mutex mutex;
    struct Store {
        std::string rootDir;
        std::string walPath;
        int fd = -1;
        std::map<std::string, CacheEntry> cache;
        std::map<std::string, std::string> sessions;
        std::map<int64_t, QueueEntry> messages;
        int64_t nextQueueId = 1;
        int64_t lastClaimId = 0;
        int64_t recordsWritten = 0;
        int64_t compactions = 0;
        int64_t tornTail = 0;
        std::string lastError;
    };
    std::unordered_map<int64_t, std::unique_ptr<Store>> stores;
    int64_t nextHandle = 1;
    std::string lastError;

    std::unique_ptr<Store>& invalid() {
        static std::unique_ptr<Store> empty;
        return empty;
    }

    void apply(Store& store, const DecodedRecord& rec) {
        switch (rec.op) {
            case kOpCacheSet:
                store.cache[rec.key] = CacheEntry{rec.value, rec.extra};
                break;
            case kOpCacheDelete:
                store.cache.erase(rec.key);
                break;
            case kOpSessionSet:
                store.sessions[rec.key] = rec.value;
                break;
            case kOpSessionDelete:
                store.sessions.erase(rec.key);
                break;
            case kOpQueuePush:
                if (rec.id > 0) {
                    QueueEntry entry;
                    entry.id = rec.id;
                    entry.queue = rec.key;
                    entry.payload = rec.value;
                    store.messages[rec.id] = entry;
                    if (rec.id >= store.nextQueueId) store.nextQueueId = rec.id + 1;
                }
                break;
            case kOpQueueAck:
                store.messages.erase(rec.id);
                break;
            case kOpQueueNack: {
                auto it = store.messages.find(rec.id);
                if (it != store.messages.end()) {
                    it->second.visibleAtMs = 0;
                    it->second.attempts++;
                }
                break;
            }
            case kOpQueueClaim: {
                auto it = store.messages.find(rec.id);
                if (it != store.messages.end()) it->second.visibleAtMs = rec.extra;
                break;
            }
            default:
                break;
        }
    }

    bool appendRecord(Store& store, uint8_t op, const std::string& key,
                      const std::string& value, int64_t id, int64_t extra) {
        std::string record = serializeRecord(op, key, value, id, extra);
        if (!writeAllFd(store.fd, record.data(), record.size())) {
            store.lastError = "WAL append failed";
            lastError = store.lastError;
            return false;
        }
        store.recordsWritten++;
        return true;
    }

    bool recover(Store& store) {
        int readFd = ::open(store.walPath.c_str(), O_RDONLY | O_CLOEXEC);
        if (readFd < 0) {
            store.lastError = "Cannot open WAL for recovery";
            return false;
        }
        struct stat st{};
        if (::fstat(readFd, &st) != 0 || st.st_size < 0 ||
            static_cast<size_t>(st.st_size) > kMaxFileBytes) {
            ::close(readFd);
            store.lastError = "WAL file exceeds recovery bounds";
            return false;
        }
        std::string data(static_cast<size_t>(st.st_size), '\0');
        size_t got = 0;
        while (got < data.size()) {
            ssize_t n = ::read(readFd, data.data() + got, data.size() - got);
            if (n > 0) { got += static_cast<size_t>(n); continue; }
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        ::close(readFd);
        if (got != data.size()) {
            store.lastError = "WAL recovery read failed";
            return false;
        }
        size_t offset = 0;
        while (offset < data.size()) {
            if (data.size() - offset < kHeaderBytes + 4) {
                store.tornTail = 1;
                break;
            }
            const uint8_t* p = reinterpret_cast<const uint8_t*>(data.data() + offset);
            if (readU32(p) != kRecordMagic) {
                store.lastError = "WAL record magic mismatch";
                return false;
            }
            uint32_t keyLen = readU32(p + 5);
            uint32_t valLen = readU32(p + 9);
            if (keyLen > kMaxKey || valLen > kMaxValue) {
                store.lastError = "WAL record length out of bounds";
                return false;
            }
            size_t total = kHeaderBytes + keyLen + valLen + 4;
            if (total > data.size() - offset) {
                store.tornTail = 1;
                break;
            }
            DecodedRecord rec;
            size_t consumed = 0;
            if (!decodeRecord(data, offset, consumed, rec)) {
                store.lastError = "WAL checksum or structure failure";
                return false;
            }
            apply(store, rec);
            offset += consumed;
        }
        if (store.tornTail && ::ftruncate(store.fd, static_cast<off_t>(offset)) != 0) {
            store.lastError = "Cannot truncate torn WAL tail";
            return false;
        }
        if (::fsync(store.fd) != 0) {
            store.lastError = "WAL fsync failed";
            return false;
        }
        return true;
    }
};

WalStoreRuntime& WalStoreRuntime::instance() {
    static WalStoreRuntime runtime;
    return runtime;
}

WalStoreRuntime::WalStoreRuntime() : impl_(new Impl()) {}

std::string WalStoreRuntime::lastError() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->lastError;
}

int64_t WalStoreRuntime::open(const std::string& rootDir) {
    WalTraceScope trace("store.open");
    if (rootDir.empty() || rootDir.size() > 2048 ||
        rootDir.find('\0') != std::string::npos || !ensureDirectory(rootDir)) {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->lastError = "Invalid or inaccessible store directory";
        return -1;
    }
    auto store = std::make_unique<Impl::Store>();
    store->rootDir = rootDir;
    store->walPath = rootDir + "/wal.log";
    store->fd = ::open(store->walPath.c_str(), O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (store->fd < 0) {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->lastError = "Cannot open WAL file";
        return -1;
    }
    if (!impl_->recover(*store)) {
        ::close(store->fd);
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->lastError = store->lastError;
        return -1;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->stores.size() >= 32) {
        ::close(store->fd);
        impl_->lastError = "Open store handle limit exceeded";
        return -1;
    }
    int64_t handle = impl_->nextHandle++;
    impl_->stores.emplace(handle, std::move(store));
    impl_->lastError.clear();
    return handle;
}

int64_t WalStoreRuntime::close(int64_t handle) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end()) return 0;
    if (it->second->fd >= 0) {
        ::fsync(it->second->fd);
        ::close(it->second->fd);
        it->second->fd = -1;
    }
    impl_->stores.erase(it);
    return 1;
}

int64_t WalStoreRuntime::sync(int64_t handle) {
    WalTraceScope trace("store.sync");
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end() || it->second->fd < 0) return 0;
    return ::fsync(it->second->fd) == 0 ? 1 : 0;
}

int64_t WalStoreRuntime::compact(int64_t handle) {
    WalTraceScope trace("store.compact");
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end() || it->second->fd < 0) return 0;
    Impl::Store& store = *it->second;
    std::string tmpPath = store.walPath + ".tmp." + std::to_string(::getpid());
    int tmpFd = ::open(tmpPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (tmpFd < 0) {
        impl_->lastError = "Cannot create compaction temp file";
        return 0;
    }
    std::string snapshot;
    int64_t now = nowMs();
    auto emit = [&](uint8_t op, const std::string& key, const std::string& value,
                    int64_t id, int64_t extra) {
        snapshot += serializeRecord(op, key, value, id, extra);
    };
    for (const auto& [key, entry] : store.cache) {
        if (entry.expiresAtMs > 0 && now >= entry.expiresAtMs) continue;
        emit(kOpCacheSet, key, entry.value, 0, entry.expiresAtMs);
    }
    for (const auto& [key, value] : store.sessions) {
        emit(kOpSessionSet, key, value, 0, 0);
    }
    for (const auto& [id, msg] : store.messages) {
        emit(kOpQueuePush, msg.queue, msg.payload, id, 0);
        if (msg.visibleAtMs > now) emit(kOpQueueClaim, msg.queue, "", id, msg.visibleAtMs);
    }
    bool ok = writeAllFd(tmpFd, snapshot.data(), snapshot.size()) && ::fsync(tmpFd) == 0;
    ::close(tmpFd);
    if (!ok) {
        ::unlink(tmpPath.c_str());
        impl_->lastError = "WAL compaction write failed";
        return 0;
    }
    ::close(store.fd);
    store.fd = -1;
    if (::rename(tmpPath.c_str(), store.walPath.c_str()) != 0) {
        ::unlink(tmpPath.c_str());
        impl_->lastError = "WAL compaction rename failed";
        return 0;
    }
    int dfd = ::open(store.rootDir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) { ::fsync(dfd); ::close(dfd); }
    store.fd = ::open(store.walPath.c_str(), O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (store.fd < 0) {
        impl_->lastError = "Cannot reopen compacted WAL";
        return 0;
    }
    store.compactions++;
    store.tornTail = 0;
    return 1;
}

std::string WalStoreRuntime::stats(int64_t handle) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end()) return "";
    const Impl::Store& store = *it->second;
    int64_t now = nowMs();
    int64_t liveCache = 0;
    for (const auto& [key, entry] : store.cache) {
        if (entry.expiresAtMs == 0 || now < entry.expiresAtMs) ++liveCache;
    }
    return "{\"cache\":" + std::to_string(liveCache) +
           ",\"sessions\":" + std::to_string(store.sessions.size()) +
           ",\"queue\":" + std::to_string(store.messages.size()) +
           ",\"records\":" + std::to_string(store.recordsWritten) +
           ",\"compactions\":" + std::to_string(store.compactions) +
           ",\"tornTail\":" + std::to_string(store.tornTail) +
           ",\"lastClaimId\":" + std::to_string(store.lastClaimId) + "}";
}

int64_t WalStoreRuntime::cacheSet(int64_t handle, const std::string& key,
                                  const std::string& value, int64_t ttlMs) {
    WalTraceScope trace("store.cacheSet");
    if (key.empty() || key.size() > kMaxKey || value.size() > kMaxValue ||
        ttlMs < 0 || ttlMs > kMaxTtlMs) return -1;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end() || it->second->fd < 0) return -1;
    Impl::Store& store = *it->second;
    if (store.cache.size() + store.sessions.size() + store.messages.size() >= kMaxEntries &&
        !store.cache.count(key)) return -1;
    int64_t expiry = ttlMs > 0 ? nowMs() + ttlMs : 0;
    if (!impl_->appendRecord(store, kOpCacheSet, key, value, 0, expiry)) return -1;
    store.cache[key] = CacheEntry{value, expiry};
    return 1;
}

std::string WalStoreRuntime::cacheGet(int64_t handle, const std::string& key) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end() || key.empty() || key.size() > kMaxKey) return "";
    auto found = it->second->cache.find(key);
    if (found == it->second->cache.end()) return "";
    if (found->second.expiresAtMs > 0 && nowMs() >= found->second.expiresAtMs) {
        it->second->cache.erase(found);
        return "";
    }
    return found->second.value;
}

int64_t WalStoreRuntime::cacheDelete(int64_t handle, const std::string& key) {
    if (key.empty() || key.size() > kMaxKey) return 0;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end() || it->second->fd < 0) return 0;
    Impl::Store& store = *it->second;
    if (!store.cache.count(key)) return 0;
    if (!impl_->appendRecord(store, kOpCacheDelete, key, "", 0, 0)) return 0;
    store.cache.erase(key);
    return 1;
}

int64_t WalStoreRuntime::sessionSet(int64_t handle, const std::string& key,
                                    const std::string& value) {
    WalTraceScope trace("store.sessionSet");
    if (key.empty() || key.size() > kMaxKey || value.size() > kMaxValue) return -1;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end() || it->second->fd < 0) return -1;
    Impl::Store& store = *it->second;
    if (store.cache.size() + store.sessions.size() + store.messages.size() >= kMaxEntries &&
        !store.sessions.count(key)) return -1;
    if (!impl_->appendRecord(store, kOpSessionSet, key, value, 0, 0)) return -1;
    store.sessions[key] = value;
    return 1;
}

std::string WalStoreRuntime::sessionGet(int64_t handle, const std::string& key) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end() || key.empty() || key.size() > kMaxKey) return "";
    auto found = it->second->sessions.find(key);
    return found == it->second->sessions.end() ? "" : found->second;
}

int64_t WalStoreRuntime::sessionDelete(int64_t handle, const std::string& key) {
    if (key.empty() || key.size() > kMaxKey) return 0;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end() || it->second->fd < 0) return 0;
    Impl::Store& store = *it->second;
    if (!store.sessions.count(key)) return 0;
    if (!impl_->appendRecord(store, kOpSessionDelete, key, "", 0, 0)) return 0;
    store.sessions.erase(key);
    return 1;
}

int64_t WalStoreRuntime::queuePush(int64_t handle, const std::string& queue,
                                   const std::string& payload) {
    WalTraceScope trace("store.queuePush");
    if (queue.empty() || queue.size() > 128 || payload.size() > kMaxValue) return -1;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end() || it->second->fd < 0) return -1;
    Impl::Store& store = *it->second;
    if (store.cache.size() + store.sessions.size() + store.messages.size() >= kMaxEntries) return -1;
    if (store.nextQueueId <= 0) return -1;
    int64_t id = store.nextQueueId;
    if (!impl_->appendRecord(store, kOpQueuePush, queue, payload, id, 0)) return -1;
    store.messages[id] = QueueEntry{id, queue, payload, 0, 0};
    store.nextQueueId++;
    return id;
}

std::string WalStoreRuntime::queueClaim(int64_t handle, const std::string& queue,
                                        int64_t visibilityMs) {
    if (queue.empty() || queue.size() > 128 || visibilityMs < 0 || visibilityMs > kMaxVisibilityMs) return "";
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end() || it->second->fd < 0) return "";
    Impl::Store& store = *it->second;
    int64_t now = nowMs();
    for (auto& [id, msg] : store.messages) {
        if (msg.queue != queue || msg.visibleAtMs > now) continue;
        int64_t claimedUntil = now + (visibilityMs > 0 ? visibilityMs : 30000);
        if (!impl_->appendRecord(store, kOpQueueClaim, queue, "", id, claimedUntil)) return "";
        msg.visibleAtMs = claimedUntil;
        store.lastClaimId = id;
        return msg.payload;
    }
    return "";
}

int64_t WalStoreRuntime::queueLastClaimId(int64_t handle) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    return it == impl_->stores.end() ? 0 : it->second->lastClaimId;
}

int64_t WalStoreRuntime::queueAck(int64_t handle, int64_t id) {
    if (id <= 0) return 0;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end() || it->second->fd < 0) return 0;
    Impl::Store& store = *it->second;
    auto msg = store.messages.find(id);
    if (msg == store.messages.end()) return 0;
    if (!impl_->appendRecord(store, kOpQueueAck, msg->second.queue, "", id, 0)) return 0;
    store.messages.erase(msg);
    return 1;
}

int64_t WalStoreRuntime::queueNack(int64_t handle, int64_t id) {
    if (id <= 0) return 0;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->stores.find(handle);
    if (it == impl_->stores.end() || it->second->fd < 0) return 0;
    Impl::Store& store = *it->second;
    auto msg = store.messages.find(id);
    if (msg == store.messages.end()) return 0;
    if (!impl_->appendRecord(store, kOpQueueNack, msg->second.queue, "", id, 0)) return 0;
    msg->second.visibleAtMs = 0;
    msg->second.attempts++;
    return 1;
}


bool WalStoreRuntime::fuzzValidateLog(const std::string& data) {
    if (data.size() > 64 * 1024 * 1024) return false;
    size_t offset = 0;
    while (offset < data.size()) {
        if (data.size() - offset < kHeaderBytes + 4) return false;
        DecodedRecord record;
        size_t consumed = 0;
        if (!decodeRecord(data, offset, consumed, record) || consumed == 0) return false;
        offset += consumed;
    }
    return true;
}

} // namespace stdlib
} // namespace nevaarize
