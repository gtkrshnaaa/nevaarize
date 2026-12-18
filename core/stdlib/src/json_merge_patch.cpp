#include "json.hpp"
#include "runtime_policy.hpp"

#include <cstddef>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace nevaarize {
namespace stdlib {
namespace {

void checkDepth(size_t depth, size_t limit) {
    if (limit != 0 && depth > limit) {
        throw std::invalid_argument("JSON Merge Patch exceeds maximum nesting depth");
    }
}

void enterContainer(std::unordered_set<const void*>& active, const void* identity) {
    if (!active.insert(identity).second) {
        throw std::invalid_argument("JSON Merge Patch detected a cyclic container");
    }
}

Value cloneJsonValue(const Value& value, size_t depth, size_t limit,
                     std::unordered_set<const void*>& active) {
    checkDepth(depth, limit);
    if (value.isArray() && value.arrayVal) {
        const void* identity = static_cast<const void*>(value.arrayVal.get());
        enterContainer(active, identity);
        std::vector<Value> items;
        items.reserve(value.arrayVal->size());
        for (const auto& item : *value.arrayVal) {
            items.push_back(cloneJsonValue(item, depth + 1, limit, active));
        }
        active.erase(identity);
        return Value::fromArray(std::move(items));
    }
    if (value.isMap() && value.mapVal) {
        const void* identity = static_cast<const void*>(value.mapVal.get());
        enterContainer(active, identity);
        auto copied = std::make_shared<MapInstance>();
        copied->entries.reserve(value.mapVal->entries.size());
        for (const auto& [key, item] : value.mapVal->entries) {
            copied->entries.emplace(key, cloneJsonValue(item, depth + 1, limit, active));
        }
        active.erase(identity);
        return Value::fromMap(std::move(copied));
    }
    return value;
}

Value mergePatchValue(const Value& target, const Value& patch, size_t depth, size_t limit,
                      std::unordered_set<const void*>& active) {
    checkDepth(depth, limit);
    if (!patch.isMap() || !patch.mapVal) {
        return cloneJsonValue(patch, depth, limit, active);
    }

    auto merged = std::make_shared<MapInstance>();
    if (target.isMap() && target.mapVal) {
        merged->entries.reserve(target.mapVal->entries.size() + patch.mapVal->entries.size());
        for (const auto& [key, item] : target.mapVal->entries) {
            merged->entries.emplace(key, cloneJsonValue(item, depth + 1, limit, active));
        }
    }

    const void* patchIdentity = static_cast<const void*>(patch.mapVal.get());
    enterContainer(active, patchIdentity);
    for (const auto& [patchKey, patchValue] : patch.mapVal->entries) {
        if (!patchKey.isString()) {
            throw std::invalid_argument("JSON Merge Patch object keys must be strings");
        }
        if (patchValue.isNil()) {
            merged->entries.erase(patchKey);
            continue;
        }
        auto existing = merged->entries.find(patchKey);
        if (existing == merged->entries.end()) {
            merged->entries.emplace(
                patchKey, mergePatchValue(Value::nil(), patchValue, depth + 1, limit, active));
        } else {
            existing->second =
                mergePatchValue(existing->second, patchValue, depth + 1, limit, active);
        }
    }
    active.erase(patchIdentity);
    return Value::fromMap(std::move(merged));
}

} // namespace

Value jsonMergePatch(const Value& target, const Value& patch) {
    clearJSONError();
    std::unordered_set<const void*> active;
    return mergePatchValue(target, patch, 0, nevaarize::maxJsonDepthLimit(), active);
}

} // namespace stdlib
} // namespace nevaarize
