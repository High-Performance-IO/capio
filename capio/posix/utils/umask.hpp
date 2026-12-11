#ifndef CAPIO_POSIX_UTILS_UMASK_HPP
#define CAPIO_POSIX_UTILS_UMASK_HPP

#include <atomic>

#include <libsyscall_intercept_hook_point.h>
#include <sys/stat.h>
#include <sys/syscall.h>

/**
 * The umask of the process, which the memory variant applies to the files it creates. It is kept
 * here because it can only be read by changing it, which other threads would see: it is read once,
 * before there are threads, and then followed through the calls to umask(2).
 */
inline std::atomic<mode_t> capio_umask{S_IWGRP | S_IWOTH};

inline void capio_read_umask() {
    const auto mask = static_cast<mode_t>(syscall_no_intercept(SYS_umask, 0));
    syscall_no_intercept(SYS_umask, mask);
    capio_umask = mask;
}

/// @brief The permissions of a file created with @p mode
inline mode_t capio_creation_mode(const mode_t mode) { return mode & 07777 & ~capio_umask; }

#endif // CAPIO_POSIX_UTILS_UMASK_HPP
