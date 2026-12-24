#ifndef NEVAARIZE_ERRNO_TEXT_HPP
#define NEVAARIZE_ERRNO_TEXT_HPP

#include <cerrno>
#include <string>

namespace nevaarize {

inline const char* errnoText(int code) {
    switch (code) {
        case 0: return "Success";
        case EPERM: return "Operation not permitted";
        case ENOENT: return "No such file or directory";
        case EINTR: return "Interrupted system call";
        case EIO: return "Input/output error";
        case EBADF: return "Bad file descriptor";
        case EAGAIN: return "Resource temporarily unavailable";
        case ENOMEM: return "Cannot allocate memory";
        case EACCES: return "Permission denied";
        case EFAULT: return "Bad address";
        case EBUSY: return "Device or resource busy";
        case EEXIST: return "File exists";
        case ENOTDIR: return "Not a directory";
        case EISDIR: return "Is a directory";
        case EINVAL: return "Invalid argument";
        case EMFILE: return "Too many open files";
        case ENOSPC: return "No space left on device";
        case EPIPE: return "Broken pipe";
        case ECHILD: return "No child processes";
        case EINPROGRESS: return "Operation now in progress";
        case ECONNRESET: return "Connection reset by peer";
        case ETIMEDOUT: return "Connection timed out";
        case ECONNREFUSED: return "Connection refused";
        case ENOSYS: return "Function not implemented";
        default: return "System error";
    }
}

inline std::string errnoMessage(int code) {
    return std::string(errnoText(code));
}

} // namespace nevaarize

#endif
