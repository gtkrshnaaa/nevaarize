/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * path_util.hpp - Lightweight POSIX path and filesystem helpers.
 */

#ifndef NEVAARIZE_PATH_UTIL_HPP
#define NEVAARIZE_PATH_UTIL_HPP

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

namespace nevaarize::path_util {

inline bool isAbsolute(std::string_view path) {
    return !path.empty() && path[0] == '/';
}

inline std::string currentPath() {
    char buffer[PATH_MAX];
    if (::getcwd(buffer, sizeof(buffer)) == nullptr) return "";
    return std::string(buffer);
}

inline std::string parentPath(std::string_view path) {
    if (path.empty()) return "";
    size_t end = path.size();
    while (end > 1 && path[end - 1] == '/') --end;
    size_t slash = path.rfind('/', end - 1);
    if (slash == std::string_view::npos) return "";
    if (slash == 0) return "/";
    size_t parentEnd = slash;
    while (parentEnd > 1 && path[parentEnd - 1] == '/') --parentEnd;
    return std::string(path.substr(0, parentEnd));
}

inline std::string filename(std::string_view path) {
    if (path.empty()) return "";
    size_t end = path.size();
    while (end > 1 && path[end - 1] == '/') --end;
    size_t slash = path.rfind('/', end - 1);
    if (slash == std::string_view::npos) return std::string(path.substr(0, end));
    return std::string(path.substr(slash + 1, end - slash - 1));
}

inline std::string extension(std::string_view path) {
    std::string name = filename(path);
    size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0) return "";
    return name.substr(dot);
}

inline std::string joinPath(const std::string& base, std::string_view child) {
    if (child.empty()) return base;
    if (isAbsolute(child)) return std::string(child);
    if (base.empty()) return std::string(child);
    if (base.back() == '/') return base + std::string(child);
    return base + "/" + std::string(child);
}

inline bool exists(const std::string& path) {
    struct stat info {};
    return ::stat(path.c_str(), &info) == 0;
}

inline bool lexists(const std::string& path) {
    struct stat info {};
    return ::lstat(path.c_str(), &info) == 0;
}

inline bool isDirectory(const std::string& path) {
    struct stat info {};
    return ::stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

inline bool isRegularFile(const std::string& path) {
    struct stat info {};
    return ::stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

inline int64_t fileSize(const std::string& path) {
    struct stat info {};
    if (::stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) return -1;
    if (info.st_size < 0) return -1;
    return static_cast<int64_t>(info.st_size);
}

inline std::string lexicalNormalize(const std::string& path) {
    bool absolute = isAbsolute(path);
    std::vector<std::string_view> parts;
    size_t index = 0;
    while (index < path.size()) {
        while (index < path.size() && path[index] == '/') ++index;
        if (index >= path.size()) break;
        size_t start = index;
        while (index < path.size() && path[index] != '/') ++index;
        std::string_view part = std::string_view(path).substr(start, index - start);
        if (part == ".") continue;
        if (part == "..") {
            if (!parts.empty() && parts.back() != "..") {
                parts.pop_back();
            } else if (!absolute) {
                parts.push_back(part);
            }
            continue;
        }
        parts.push_back(part);
    }
    std::string out = absolute ? "/" : "";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i != 0 || absolute) {
            if (!out.empty() && out.back() != '/') out.push_back('/');
        }
        out.append(parts[i]);
    }
    if (out.empty()) return absolute ? "/" : ".";
    return out;
}

inline std::string weaklyCanonical(const std::string& path) {
    std::string absolutePath = isAbsolute(path) ? path : joinPath(currentPath(), path);
    std::string normalized = lexicalNormalize(absolutePath);
    size_t split = normalized.size();
    while (split > 0) {
        std::string candidate = normalized.substr(0, split == 0 ? 0 : split);
        char resolved[PATH_MAX];
        if (::realpath(candidate.c_str(), resolved) != nullptr) {
            std::string result(resolved);
            if (split < normalized.size()) {
                std::string remainder = normalized.substr(split);
                if (!remainder.empty() && remainder[0] != '/') result.push_back('/');
                result += remainder;
            }
            return lexicalNormalize(result);
        }
        if (split <= 1) break;
        size_t slash = normalized.rfind('/', split - 1);
        if (slash == std::string::npos) break;
        split = slash == 0 ? 1 : slash;
    }
    return normalized;
}

inline bool createDirectory(const std::string& path) {
    return ::mkdir(path.c_str(), 0777) == 0;
}

inline bool createDirectories(const std::string& path) {
    if (path.empty()) return false;
    if (isDirectory(path)) return false;
    bool createdAny = false;
    std::string current;
    size_t index = 0;
    if (path[0] == '/') {
        current = "/";
        index = 1;
    }
    while (index < path.size()) {
        while (index < path.size() && path[index] == '/') ++index;
        if (index >= path.size()) break;
        size_t start = index;
        while (index < path.size() && path[index] != '/') ++index;
        std::string_view part = std::string_view(path).substr(start, index - start);
        if (part == ".") continue;
        if (!current.empty() && current.back() != '/') current.push_back('/');
        current.append(part);
        if (::mkdir(current.c_str(), 0777) == 0) {
            createdAny = true;
            continue;
        }
        if (errno == EEXIST && isDirectory(current)) continue;
        return false;
    }
    return createdAny;
}

inline bool removePath(const std::string& path) {
    struct stat info {};
    if (::lstat(path.c_str(), &info) != 0) return false;
    if (S_ISDIR(info.st_mode)) return ::rmdir(path.c_str()) == 0;
    return ::unlink(path.c_str()) == 0;
}

inline std::vector<std::string> readDirectoryNames(const std::string& path) {
    std::vector<std::string> entries;
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return entries;
    alignas(8) unsigned char buffer[4096];
    for (;;) {
        long count = ::syscall(SYS_getdents64, fd, buffer, sizeof(buffer));
        if (count <= 0) break;
        size_t offset = 0;
        while (offset < static_cast<size_t>(count)) {
            struct LinuxDirent64 {
                uint64_t inode;
                int64_t offset;
                unsigned short recordLength;
                unsigned char type;
                char name[1];
            };
            const LinuxDirent64* entry = reinterpret_cast<const LinuxDirent64*>(buffer + offset);
            if (entry->recordLength == 0 || offset + entry->recordLength > static_cast<size_t>(count)) break;
            const char* name = entry->name;
            if (std::strcmp(name, ".") != 0 && std::strcmp(name, "..") != 0) {
                entries.emplace_back(name);
            }
            offset += entry->recordLength;
        }
    }
    ::close(fd);
    return entries;
}

inline bool removeAllInternal(const std::string& path, uint64_t& removedCount) {
    struct stat info {};
    if (::lstat(path.c_str(), &info) != 0) {
        return errno == ENOENT;
    }
    if (!S_ISDIR(info.st_mode)) {
        if (::unlink(path.c_str()) != 0) return false;
        ++removedCount;
        return true;
    }
    std::vector<std::string> children = readDirectoryNames(path);
    for (const std::string& child : children) {
        if (!removeAllInternal(joinPath(path, child), removedCount)) return false;
    }
    if (::rmdir(path.c_str()) != 0) return false;
    ++removedCount;
    return true;
}

inline bool removeAll(const std::string& path, uint64_t& removedCount) {
    removedCount = 0;
    return removeAllInternal(path, removedCount);
}

inline bool renamePath(const std::string& oldPath, const std::string& newPath) {
    return ::rename(oldPath.c_str(), newPath.c_str()) == 0;
}

inline std::vector<std::string> listDirectoryNames(const std::string& path) {
    std::vector<std::string> entries = readDirectoryNames(path);
    std::sort(entries.begin(), entries.end());
    return entries;
}

inline bool isDirectoryLink(const std::string& path) {
    struct stat info {};
    return ::lstat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

} // namespace nevaarize::path_util

#endif // NEVAARIZE_PATH_UTIL_HPP
