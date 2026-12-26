#ifndef NEVAARIZE_PROCESS_SANDBOX_LINUX_HPP
#define NEVAARIZE_PROCESS_SANDBOX_LINUX_HPP

#include <cstdint>
#include <string>
#include <sys/types.h>

namespace nevaarize::process_sandbox {

bool sandboxRequestedByEnv();
bool prepareSandboxRoot(int64_t handle, std::string& rootDir);
void cleanupSandboxRoot(const std::string& rootDir);
int prepareSandboxCgroup(int64_t handle, std::string& cgroupPath);
bool attachSandboxCgroup(const std::string& cgroupPath, pid_t pid);
void cleanupSandboxCgroup(const std::string& cgroupPath);
[[noreturn]] void runSandboxedChild(const std::string& resolvedPath, char** argv,
                                    char** envp, const std::string& cwd,
                                    const std::string& rootDir,
                                    const std::string& inputPath = std::string());

} // namespace nevaarize::process_sandbox

#endif
