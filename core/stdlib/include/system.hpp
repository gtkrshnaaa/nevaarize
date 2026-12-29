/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * System.hpp - Filesystem, environment, process, and argument runtime.
 */

#ifndef NEVAARIZE_STDLIB_SYSTEM_HPP
#define NEVAARIZE_STDLIB_SYSTEM_HPP

#include <atomic>
#include <cstdint>
#include "shardedMutex.hpp"
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace nevaarize {
namespace stdlib {

struct ProcessResult {
    int exitCode = -1;
    bool timedOut = false;
    std::string stdoutText;
    std::string stderrText;
};

struct ParsedCliArgs {
    std::vector<std::string> positionals;
    std::unordered_map<std::string, std::string> values;
    std::unordered_map<std::string, bool> booleans;
    bool help = false;
    std::string error;
};

struct ParsedCliCommand {
    std::string command;
    std::vector<std::string> args;
    std::unordered_map<std::string, std::string> values;
    std::unordered_map<std::string, bool> booleans;
    bool help = false;
    bool known = false;
    std::string error;
};

ParsedCliArgs parseCliArgs(const std::vector<std::string>& args);
ParsedCliCommand parseCliCommand(const std::vector<std::string>& rawArgs,
                                 const std::unordered_map<std::string, std::string>& commandSpecs);
std::string formatCliHelp(const std::string& appName,
                          const std::string& description,
                          const std::unordered_map<std::string, std::string>& commandSpecs);

class SystemRuntime {
public:
    static SystemRuntime& instance();

    void setProgramArgs(std::vector<std::string> args);
    std::vector<std::string> programArgs() const;

    int64_t fileOpen(const std::string& path, int64_t mode);
    std::string fileRead(int64_t handle, int64_t count);
    int64_t fileWrite(int64_t handle, const std::string& data);
    int64_t fileSeek(int64_t handle, int64_t offset, int64_t whence);
    int64_t fileClose(int64_t handle);
    int64_t fileFlush(int64_t handle);

    int64_t fileSize(const std::string& path);
    int64_t fileExists(const std::string& path);
    int64_t isDir(const std::string& path);
    int64_t isFile(const std::string& path);
    std::vector<std::string> listDir(const std::string& path);
    int64_t mkdir(const std::string& path);
    int64_t mkdirAll(const std::string& path);
    int64_t remove(const std::string& path);
    int64_t removeAll(const std::string& path);
    int64_t rename(const std::string& oldPath, const std::string& newPath);
    std::string cwd();
    int64_t chdir(const std::string& path);

    std::string pathJoin(const std::string& base, const std::string& child);
    std::string pathDirname(const std::string& path);
    std::string pathBasename(const std::string& path);
    std::string pathExt(const std::string& path);
    std::string pathNormalize(const std::string& path);
    std::string pathAbs(const std::string& path);

    int64_t copyFile(const std::string& src, const std::string& dst);
    int64_t moveFile(const std::string& src, const std::string& dst);
    std::string tempDir();
    std::string tempFile(const std::string& prefix);
    std::vector<std::string> readLines(const std::string& path);
    int64_t writeAtomic(const std::string& path, const std::string& content);
    std::vector<std::string> walkDir(const std::string& root);
    std::vector<std::string> globPaths(const std::string& pattern);

    std::string envGet(const std::string& name);
    std::string which(const std::string& program);
    int64_t envSet(const std::string& name, const std::string& value);
    int64_t processId();
    int64_t waitSignal(int64_t timeoutMs);

    ProcessResult runProcess(const std::string& program,
                             const std::vector<std::string>& args,
                             const std::string& input,
                             int64_t timeoutMs);

private:
    struct FileEntry {
        int fd = -1;
        std::mutex mutex;
    };

    SystemRuntime() = default;

    std::shared_ptr<FileEntry> lookupFile(int64_t handle) const;
    bool tryAcquireFileSlot();
    std::mutex& stripeFor(int64_t handle) const;
    bool canRead() const;
    bool canWrite() const;

    mutable nevaarize::ShardedMutex handlesMutex;
    std::unordered_map<int64_t, std::shared_ptr<FileEntry>> files;
    std::atomic<int64_t> nextHandle{1};
    std::atomic<size_t> fileCount{0};

    mutable std::mutex argsMutex;
    std::vector<std::string> arguments;
};

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_SYSTEM_HPP
