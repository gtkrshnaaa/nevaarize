#include "sandbox_linux.hpp"
#include "runtime_policy.hpp"

#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace nevaarize::process_sandbox {
namespace {

constexpr size_t kPathCap = 4096;
constexpr uint32_t kDenyErrno = SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA);

bool envEnabled(const char* name) {
    const char* raw = std::getenv(name);
    if (!raw || !*raw || (raw[0] == '0' && raw[1] == '\0')) return false;
    return true;
}

size_t appendText(char* dst, size_t cap, size_t used, const char* text) {
    size_t len = std::strlen(text);
    if (used + len >= cap) {
        if (cap > 0) dst[cap - 1] = '\0';
        return cap;
    }
    std::memcpy(dst + used, text, len);
    dst[used + len] = '\0';
    return used + len;
}

size_t writeDecimal(char* dst, size_t cap, int64_t value) {
    char tmp[32];
    size_t count = 0;
    uint64_t v = value < 0 ? 0 : static_cast<uint64_t>(value);
    do {
        tmp[count++] = static_cast<char>('0' + (v % 10));
        v /= 10;
    } while (v != 0 && count < sizeof(tmp));
    size_t used = 0;
    while (count > 0 && used + 1 < cap) dst[used++] = tmp[--count];
    if (used < cap) dst[used] = '\0';
    return used;
}

void joinPath(char* out, size_t cap, const char* base, const char* suffix) {
    size_t used = appendText(out, cap, 0, base ? base : "");
    if (used < cap && (used == 0 || out[used - 1] != '/')) used = appendText(out, cap, used, "/");
    used = appendText(out, cap, used, suffix ? suffix : "");
    if (used < cap) out[used] = '\0';
    else if (cap > 0) out[cap - 1] = '\0';
}

bool ensureDirectory(const char* path, mode_t mode) {
    if (::mkdir(path, mode) == 0) return true;
    if (errno != EEXIST) return false;
    struct stat st {};
    return ::stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

bool writeTextFile(const char* path, const char* text, bool create = false) {
    int flags = O_WRONLY | O_CLOEXEC;
    if (create) flags |= O_CREAT | O_TRUNC;
    int fd = ::open(path, flags, 0600);
    if (fd < 0) return false;
    size_t length = std::strlen(text);
    size_t written = 0;
    while (written < length) {
        ssize_t n = ::write(fd, text + written, length - written);
        if (n > 0) {
            written += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        ::close(fd);
        return false;
    }
    bool ok = ::close(fd) == 0;
    return ok;
}

bool writeNumberFile(const char* path, int64_t value, const char* suffix = "\n") {
    char text[64];
    size_t used = writeDecimal(text, sizeof(text) - 2, value);
    if (!suffix) suffix = "";
    used = appendText(text, sizeof(text), used, suffix);
    return writeTextFile(path, text, false);
}

bool bindReadOnly(const char* source, const char* target, bool directory) {
    if (directory) {
        if (!ensureDirectory(target, 0755)) return false;
    } else {
        int fd = ::open(target, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
        if (fd < 0) return false;
        ::close(fd);
    }
    if (::mount(source, target, nullptr, MS_BIND | (directory ? MS_REC : 0), nullptr) != 0) {
        return false;
    }
    return ::mount(nullptr, target, nullptr,
                   MS_BIND | MS_REMOUNT | MS_RDONLY | MS_NOSUID | MS_NODEV,
                   nullptr) == 0;
}

bool mountTensor(const char* source, const char* target, const char* type,
                 unsigned long flags, const char* data) {
    return ::mount(source, target, type, flags, data) == 0;
}

bool bindInputFile(const std::string& rootDir, const std::string& inputPath) {
    if (inputPath.empty()) return true;
    if (inputPath.size() >= kPathCap || inputPath[0] != '/') return false;
    struct stat inputStat {};
    if (::stat(inputPath.c_str(), &inputStat) != 0) return true;
    if (!S_ISREG(inputStat.st_mode)) return false;
    char target[kPathCap];
    size_t used = appendText(target, sizeof(target), 0, rootDir.c_str());
    size_t pos = 0;
    while (pos < inputPath.size()) {
        while (pos < inputPath.size() && inputPath[pos] == '/') ++pos;
        if (pos >= inputPath.size()) break;
        size_t end = inputPath.find('/', pos);
        if (end == std::string::npos) end = inputPath.size();
        std::string component = inputPath.substr(pos, end - pos);
        if (component == ".." || component == ".") return false;
        used = appendText(target, sizeof(target), used, "/");
        used = appendText(target, sizeof(target), used, component.c_str());
        if (used >= sizeof(target)) return false;
        bool last = end >= inputPath.size();
        if (last) {
            int fd = ::open(target, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
            if (fd < 0) return false;
            ::close(fd);
            return bindReadOnly(inputPath.c_str(), target, false);
        }
        if (!ensureDirectory(target, 0755)) return false;
        pos = end + 1;
    }
    return false;
}

bool openConstrainedRoot(const std::string& rootDir, const std::string& inputPath) {
    if (rootDir.empty()) return false;
    if (!mountTensor("tmpfs", rootDir.c_str(), "tmpfs",
                     MS_NOSUID | MS_NODEV, "mode=0755,size=32m")) {
        return false;
    }
    char path[kPathCap];
    static const char* kDirs[] = {
        "usr", "proc", "dev", "tmp", "etc", "oldroot", "nva"
    };
    for (const char* dir : kDirs) {
        joinPath(path, sizeof(path), rootDir.c_str(), dir);
        if (!ensureDirectory(path, 0755)) return false;
    }

    const char* links[][2] = {
        {"bin", "usr/bin"},
        {"lib", "usr/lib"},
        {"lib64", "usr/lib64"},
        {"sbin", "usr/sbin"},
    };
    for (const auto& link : links) {
        joinPath(path, sizeof(path), rootDir.c_str(), link[0]);
        if (::symlink(link[1], path) != 0 && errno != EEXIST) return false;
    }
    char target[kPathCap];
    joinPath(target, sizeof(target), rootDir.c_str(), "usr");
    if (!bindReadOnly("/usr", target, true)) return false;

    const char* etcFiles[] = {"/etc/ld.so.cache", "/etc/ld.so.conf"};
    for (const char* file : etcFiles) {
        struct stat st {};
        if (::stat(file, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        const char* name = file + 5;
        joinPath(path, sizeof(path), rootDir.c_str(), "etc");
        size_t used = appendText(path, sizeof(path), std::strlen(path), "/");
        appendText(path, sizeof(path), used, name);
        joinPath(target, sizeof(target), rootDir.c_str(), "etc");
        used = appendText(target, sizeof(target), std::strlen(target), "/");
        appendText(target, sizeof(target), used, name);
        if (!bindReadOnly(file, target, false)) return false;
    }

    joinPath(path, sizeof(path), rootDir.c_str(), "nva/nevaarize");
    char selfPath[kPathCap];
    ssize_t selfLen = ::readlink("/proc/self/exe", selfPath, sizeof(selfPath) - 1);
    if (selfLen <= 0 || selfLen >= static_cast<ssize_t>(sizeof(selfPath))) return false;
    selfPath[selfLen] = '\0';
    if (!bindReadOnly(selfPath, path, false)) return false;

    joinPath(target, sizeof(target), rootDir.c_str(), "dev");
    if (!mountTensor("tmpfs", target, "tmpfs", MS_NOSUID | MS_NOEXEC,
                     "mode=0755,size=1m")) return false;
    const char* devFiles[] = {"/dev/null", "/dev/zero", "/dev/urandom", "/dev/random"};
    for (const char* dev : devFiles) {
        joinPath(target, sizeof(target), rootDir.c_str(), "dev");
        size_t used = appendText(target, sizeof(target), std::strlen(target), "/");
        appendText(target, sizeof(target), used, dev + 5);
        int fd = ::open(target, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
        if (fd < 0) return false;
        ::close(fd);
        if (::mount(dev, target, nullptr, MS_BIND, nullptr) != 0) return false;
    }
    joinPath(target, sizeof(target), rootDir.c_str(), "dev/shm");
    if (!ensureDirectory(target, 01777)) return false;
    const char* devLinks[][2] = {
        {"fd", "/proc/self/fd"},
        {"stdin", "/proc/self/fd/0"},
        {"stdout", "/proc/self/fd/1"},
        {"stderr", "/proc/self/fd/2"},
    };
    for (const auto& link : devLinks) {
        joinPath(target, sizeof(target), rootDir.c_str(), "dev");
        size_t used = appendText(target, sizeof(target), std::strlen(target), "/");
        appendText(target, sizeof(target), used, link[0]);
        if (::symlink(link[1], target) != 0 && errno != EEXIST) return false;
    }

    joinPath(target, sizeof(target), rootDir.c_str(), "tmp");
    if (!mountTensor("tmpfs", target, "tmpfs", MS_NOSUID | MS_NODEV,
                     "mode=1777,size=16m")) return false;
    if (!bindInputFile(rootDir, inputPath)) return false;

    if (::chdir(rootDir.c_str()) != 0) return false;
    if (::syscall(SYS_pivot_root, ".", "oldroot") != 0) return false;
    if (::chdir("/") != 0) return false;
    ::umount2("/oldroot", MNT_DETACH);
    ::rmdir("/oldroot");
    return true;
}

bool installSeccomp() {
    struct sock_filter filter[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
#define NVA_DENY_SYSCALL(name) \
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_##name, 0, 1), \
        BPF_STMT(BPF_RET | BPF_K, kDenyErrno)
#ifdef __NR_socket
        NVA_DENY_SYSCALL(socket),
#endif
#ifdef __NR_socketpair
        NVA_DENY_SYSCALL(socketpair),
#endif
#ifdef __NR_connect
        NVA_DENY_SYSCALL(connect),
#endif
#ifdef __NR_bind
        NVA_DENY_SYSCALL(bind),
#endif
#ifdef __NR_listen
        NVA_DENY_SYSCALL(listen),
#endif
#ifdef __NR_accept
        NVA_DENY_SYSCALL(accept),
#endif
#ifdef __NR_accept4
        NVA_DENY_SYSCALL(accept4),
#endif
#ifdef __NR_sendto
        NVA_DENY_SYSCALL(sendto),
#endif
#ifdef __NR_recvfrom
        NVA_DENY_SYSCALL(recvfrom),
#endif
#ifdef __NR_sendmsg
        NVA_DENY_SYSCALL(sendmsg),
#endif
#ifdef __NR_recvmsg
        NVA_DENY_SYSCALL(recvmsg),
#endif
#ifdef __NR_sendmmsg
        NVA_DENY_SYSCALL(sendmmsg),
#endif
#ifdef __NR_recvmmsg
        NVA_DENY_SYSCALL(recvmmsg),
#endif
#ifdef __NR_setsockopt
        NVA_DENY_SYSCALL(setsockopt),
#endif
#ifdef __NR_getsockopt
        NVA_DENY_SYSCALL(getsockopt),
#endif
#ifdef __NR_shutdown
        NVA_DENY_SYSCALL(shutdown),
#endif
#ifdef __NR_ptrace
        NVA_DENY_SYSCALL(ptrace),
#endif
#ifdef __NR_process_vm_readv
        NVA_DENY_SYSCALL(process_vm_readv),
#endif
#ifdef __NR_process_vm_writev
        NVA_DENY_SYSCALL(process_vm_writev),
#endif
#ifdef __NR_mount
        NVA_DENY_SYSCALL(mount),
#endif
#ifdef __NR_umount2
        NVA_DENY_SYSCALL(umount2),
#endif
#ifdef __NR_pivot_root
        NVA_DENY_SYSCALL(pivot_root),
#endif
#ifdef __NR_chroot
        NVA_DENY_SYSCALL(chroot),
#endif
#ifdef __NR_unshare
        NVA_DENY_SYSCALL(unshare),
#endif
#ifdef __NR_setns
        NVA_DENY_SYSCALL(setns),
#endif
#ifdef __NR_clone
        NVA_DENY_SYSCALL(clone),
#endif
#ifdef __NR_clone3
        NVA_DENY_SYSCALL(clone3),
#endif
#ifdef __NR_fork
        NVA_DENY_SYSCALL(fork),
#endif
#ifdef __NR_vfork
        NVA_DENY_SYSCALL(vfork),
#endif
#ifdef __NR_execveat
        NVA_DENY_SYSCALL(execveat),
#endif
#ifdef __NR_setuid
        NVA_DENY_SYSCALL(setuid),
#endif
#ifdef __NR_setgid
        NVA_DENY_SYSCALL(setgid),
#endif
#ifdef __NR_setreuid
        NVA_DENY_SYSCALL(setreuid),
#endif
#ifdef __NR_setregid
        NVA_DENY_SYSCALL(setregid),
#endif
#ifdef __NR_setresuid
        NVA_DENY_SYSCALL(setresuid),
#endif
#ifdef __NR_setresgid
        NVA_DENY_SYSCALL(setresgid),
#endif
#ifdef __NR_setgroups
        NVA_DENY_SYSCALL(setgroups),
#endif
#ifdef __NR_capset
        NVA_DENY_SYSCALL(capset),
#endif
#ifdef __NR_keyctl
        NVA_DENY_SYSCALL(keyctl),
#endif
#ifdef __NR_add_key
        NVA_DENY_SYSCALL(add_key),
#endif
#ifdef __NR_request_key
        NVA_DENY_SYSCALL(request_key),
#endif
#ifdef __NR_init_module
        NVA_DENY_SYSCALL(init_module),
#endif
#ifdef __NR_finit_module
        NVA_DENY_SYSCALL(finit_module),
#endif
#ifdef __NR_delete_module
        NVA_DENY_SYSCALL(delete_module),
#endif
#ifdef __NR_kexec_load
        NVA_DENY_SYSCALL(kexec_load),
#endif
#ifdef __NR_kexec_file_load
        NVA_DENY_SYSCALL(kexec_file_load),
#endif
#ifdef __NR_reboot
        NVA_DENY_SYSCALL(reboot),
#endif
#ifdef __NR_swapon
        NVA_DENY_SYSCALL(swapon),
#endif
#ifdef __NR_swapoff
        NVA_DENY_SYSCALL(swapoff),
#endif
#ifdef __NR_bpf
        NVA_DENY_SYSCALL(bpf),
#endif
#ifdef __NR_perf_event_open
        NVA_DENY_SYSCALL(perf_event_open),
#endif
#ifdef __NR_userfaultfd
        NVA_DENY_SYSCALL(userfaultfd),
#endif
#ifdef __NR_io_uring_setup
        NVA_DENY_SYSCALL(io_uring_setup),
#endif
#ifdef __NR_open_by_handle_at
        NVA_DENY_SYSCALL(open_by_handle_at),
#endif
#ifdef __NR_name_to_handle_at
        NVA_DENY_SYSCALL(name_to_handle_at),
#endif
#ifdef __NR_syslog
        NVA_DENY_SYSCALL(syslog),
#endif
#ifdef __NR_acct
        NVA_DENY_SYSCALL(acct),
#endif
#ifdef __NR_quotactl
        NVA_DENY_SYSCALL(quotactl),
#endif
#ifdef __NR_fanotify_init
        NVA_DENY_SYSCALL(fanotify_init),
#endif
#undef NVA_DENY_SYSCALL
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog program {};
    program.len = static_cast<unsigned short>(
        sizeof(filter) / sizeof(filter[0]));
    program.filter = filter;
    if (::syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program) == 0) return true;
    return ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == 0;
}

void setupUserNamespace() {
    uid_t uid = ::getuid();
    gid_t gid = ::getgid();
    ::prctl(PR_SET_DUMPABLE, 1, 0, 0, 0);
    if (::unshare(CLONE_NEWUSER) != 0) ::_exit(126);
    writeTextFile("/proc/self/setgroups", "deny", false);
    char text[64];
    size_t used = appendText(text, sizeof(text), 0, "0 ");
    used += writeDecimal(text + used, sizeof(text) - used, static_cast<int64_t>(uid));
    appendText(text, sizeof(text), used, " 1");
    if (!writeTextFile("/proc/self/uid_map", text, false)) ::_exit(126);
    used = appendText(text, sizeof(text), 0, "0 ");
    used += writeDecimal(text + used, sizeof(text) - used, static_cast<int64_t>(gid));
    appendText(text, sizeof(text), used, " 1");
    if (!writeTextFile("/proc/self/gid_map", text, false)) ::_exit(126);
    ::prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
}

bool sameExecutable(const std::string& resolvedPath) {
    struct stat selfStat {};
    struct stat targetStat {};
    if (::stat("/proc/self/exe", &selfStat) != 0) return false;
    if (resolvedPath == "/proc/self/exe") return true;
    if (::stat(resolvedPath.c_str(), &targetStat) != 0) return false;
    return selfStat.st_dev == targetStat.st_dev && selfStat.st_ino == targetStat.st_ino;
}

void applyChildSeccomp() {
    if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) ::_exit(126);
    if (!installSeccomp()) ::_exit(126);
}

} // namespace

bool sandboxRequestedByEnv() {
    return envEnabled("NEVAARIZE_ORCHESTRATOR_SANDBOX");
}

bool prepareSandboxRoot(int64_t handle, std::string& rootDir) {
    rootDir.clear();
    const char* baseEnv = std::getenv("NEVAARIZE_ORCHESTRATOR_SANDBOX_ROOT");
    const char* base = (baseEnv && *baseEnv) ? baseEnv : "/tmp";
    static uint64_t counter = 0;
    char path[kPathCap];
    size_t used = appendText(path, sizeof(path), 0, base);
    if (used > 0 && path[used - 1] != '/') used = appendText(path, sizeof(path), used, "/");
    used = appendText(path, sizeof(path), used, "nva-sandbox-");
    used += writeDecimal(path + used, sizeof(path) - used, ::getpid());
    path[used++] = '-';
    used += writeDecimal(path + used, sizeof(path) - used, handle);
#ifdef __NR_gettid
    path[used++] = '-';
    used += writeDecimal(path + used, sizeof(path) - used,
                        static_cast<int64_t>(__sync_add_and_fetch(&counter, 1)));
#else
    (void)counter;
#endif
    if (used >= sizeof(path)) return false;
    path[used] = '\0';
    if (!ensureDirectory(path, 0700)) return false;
    rootDir = path;
    return true;
}

void cleanupSandboxRoot(const std::string& rootDir) {
    if (rootDir.empty()) return;
    ::rmdir(rootDir.c_str());
}

int prepareSandboxCgroup(int64_t handle, std::string& cgroupPath) {
    cgroupPath.clear();
    const char* root = std::getenv("NEVAARIZE_ORCHESTRATOR_CGROUP_ROOT");
    if (!root || !*root) return 1;
    if (!ensureDirectory(root, 0755)) return 0;
    char controllers[kPathCap];
    joinPath(controllers, sizeof(controllers), root, "cgroup.controllers");
    struct stat st {};
    if (::stat(controllers, &st) != 0) return 0;
    static uint64_t counter = 0;
    char path[kPathCap];
    size_t used = appendText(path, sizeof(path), 0, root);
    if (used > 0 && path[used - 1] != '/') used = appendText(path, sizeof(path), used, "/");
    used = appendText(path, sizeof(path), used, "nva-");
    used += writeDecimal(path + used, sizeof(path) - used, ::getpid());
    path[used++] = '-';
    used += writeDecimal(path + used, sizeof(path) - used, handle);
    path[used++] = '-';
    used += writeDecimal(path + used, sizeof(path) - used,
                        static_cast<int64_t>(__sync_add_and_fetch(&counter, 1)));
    if (used >= sizeof(path)) return 0;
    path[used] = '\0';
    if (::mkdir(path, 0755) != 0) return 0;
    char file[kPathCap];

    auto touchCgroupFile = [&](const char* name) -> bool {
        char item[kPathCap];
        joinPath(item, sizeof(item), path, name);
        struct stat itemStat {};
        if (::stat(item, &itemStat) == 0) return true;
        int itemFd = ::open(item, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
        if (itemFd < 0) return false;
        ::close(itemFd);
        return true;
    };
    if (!touchCgroupFile("memory.max") || !touchCgroupFile("cpu.max") ||
        !touchCgroupFile("pids.max") || !touchCgroupFile("cgroup.procs")) {
        cleanupSandboxCgroup(path);
        return 0;
    }
    joinPath(file, sizeof(file), path, "memory.max");
    size_t memory = nevaarize::workerMemoryLimitBytes();
    if (memory == 0 || !writeNumberFile(file, static_cast<int64_t>(memory))) {
        cleanupSandboxCgroup(path);
        return 0;
    }
    joinPath(file, sizeof(file), path, "cpu.max");
    size_t cpus = nevaarize::availableCpuCount();
    if (cpus == 0) cpus = 1;
    if (cpus > 64) cpus = 64;
    char cpuText[64];
    size_t cpuUsed = writeDecimal(cpuText, sizeof(cpuText) - 8,
                                  static_cast<int64_t>(cpus * 100000));
    appendText(cpuText, sizeof(cpuText), cpuUsed, " 100000\n");
    if (!writeTextFile(file, cpuText, false)) {
        cleanupSandboxCgroup(path);
        return 0;
    }
    joinPath(file, sizeof(file), path, "pids.max");
    size_t pids = nevaarize::workerProcessLimit();
    if (pids == 0) pids = 64;
    if (!writeNumberFile(file, static_cast<int64_t>(pids))) {
        cleanupSandboxCgroup(path);
        return 0;
    }
    joinPath(file, sizeof(file), path, "cgroup.procs");
    int fd = ::open(file, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        cleanupSandboxCgroup(path);
        return 0;
    }
    ::close(fd);
    cgroupPath = path;
    return 1;
}

bool attachSandboxCgroup(const std::string& cgroupPath, pid_t pid) {
    if (cgroupPath.empty() || pid <= 0) return true;
    char path[kPathCap];
    joinPath(path, sizeof(path), cgroupPath.c_str(), "cgroup.procs");
    char text[32];
    writeDecimal(text, sizeof(text), static_cast<int64_t>(pid));
    return writeTextFile(path, text, false);
}

void cleanupSandboxCgroup(const std::string& cgroupPath) {
    if (cgroupPath.empty()) return;
    char path[kPathCap];
    joinPath(path, sizeof(path), cgroupPath.c_str(), "cgroup.kill");
    writeTextFile(path, "1", false);
    static const char* kFiles[] = {
        "cgroup.procs", "memory.max", "cpu.max", "pids.max", "cgroup.kill",
        "cgroup.events", "memory.current", "pids.current"
    };
    for (const char* name : kFiles) {
        joinPath(path, sizeof(path), cgroupPath.c_str(), name);
        ::unlink(path);
    }
    for (int attempt = 0; attempt < 8; ++attempt) {
        if (::rmdir(cgroupPath.c_str()) == 0) return;
        if (errno != EBUSY && errno != ENOTEMPTY) return;
    }
}

[[noreturn]] void runSandboxedChild(const std::string& resolvedPath, char** argv,
                                    char** envp, const std::string& cwd,
                                    const std::string& rootDir,
                                    const std::string& inputPath) {
    const int namespaceFlags = CLONE_NEWNS | CLONE_NEWNET | CLONE_NEWUTS | CLONE_NEWIPC | CLONE_NEWCGROUP;
    bool userNamespaceReady = false;
    if (::unshare(namespaceFlags) != 0) {
        setupUserNamespace();
        userNamespaceReady = true;
        if (::unshare(namespaceFlags) != 0) {
            ::_exit(126);
        }
    }
    if (::sethostname("nevaarize-sandbox", 17) != 0) ::_exit(126);
    if (::mount(nullptr, "/", nullptr, MS_REC | MS_PRIVATE, nullptr) != 0) ::_exit(126);
    bool selfExecutable = sameExecutable(resolvedPath);
    if (!openConstrainedRoot(rootDir, inputPath)) ::_exit(126);
    if (::unshare(CLONE_NEWPID) != 0) ::_exit(126);
    pid_t initPid = ::fork();
    if (initPid < 0) ::_exit(126);
    if (initPid > 0) {
        int status = 0;
        while (::waitpid(initPid, &status, 0) < 0) {
            if (errno == EINTR) continue;
            ::_exit(126);
        }
        if (WIFEXITED(status)) ::_exit(WEXITSTATUS(status));
        if (WIFSIGNALED(status)) {
            int sig = WTERMSIG(status);
            ::signal(sig, SIG_DFL);
            ::raise(sig);
            ::_exit(128 + sig);
        }
        ::_exit(126);
    }
    ::prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0);
    if (::getppid() == 1) ::_exit(126);
    if (!mountTensor("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, nullptr)) {
        ::_exit(126);
    }
    if (::mount(nullptr, "/", nullptr, MS_REMOUNT | MS_RDONLY | MS_NOSUID | MS_NODEV,
                nullptr) != 0) {
        ::_exit(126);
    }
    if (!userNamespaceReady) setupUserNamespace();
    const char* execPath = selfExecutable ? "/nva/nevaarize" : resolvedPath.c_str();
    if (cwd.empty()) {
        if (::chdir("/") != 0) ::_exit(126);
    } else if (::chdir(cwd.c_str()) != 0) {
        ::_exit(126);
    }
    applyChildSeccomp();
    ::execve(execPath, argv, envp);
    ::_exit(errno == ENOENT ? 127 : 126);
}

} // namespace nevaarize::process_sandbox
