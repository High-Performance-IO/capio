#ifndef CAPIO_COMMON_SYSCALL_HPP
#define CAPIO_COMMON_SYSCALL_HPP

#include <cstdint>
#include <cstdlib>

#ifdef __APPLE__
#include <pthread.h>
#else
#include <sys/syscall.h>
#endif
#include <sys/types.h>
#include <unistd.h>

#include "common/platform.hpp"

#ifdef __CAPIO_POSIX

#include <libsyscall_intercept_hook_point.h>

#define capio_syscall syscall_no_intercept

/* Allows CAPIO to deactivate syscalls hooking. */
inline thread_local bool syscall_no_intercept_flag = false;

inline char *syscall_no_intercept_realpath(const char *path, char *resolved) {
    syscall_no_intercept_flag = true;
    char *res                 = realpath(path, resolved);
    syscall_no_intercept_flag = false;
    return res;
}

#define capio_realpath syscall_no_intercept_realpath

/*
 * Code of one variant of the library only, as a block: MEMORY_MODE({ ... }) is kept in
 * libcapio_posix.so, where files are in the memory of the server, FS_MODE({ ... }) in
 * libcapio_posix_fs.so, where they are on the file system. The other one expands to nothing.
 */
#if CAPIO_MEM_STREAM
#define MEMORY_MODE(...) __VA_ARGS__
#define FS_MODE(...)
#else
#define MEMORY_MODE(...)
#define FS_MODE(...) __VA_ARGS__
#endif

/**
 * Return the kernel thread identifier without triggering syscall interception.
 *
 * @return Thread identifier of the calling thread.
 */
inline pid_t capio_tid() noexcept { return static_cast<pid_t>(capio_syscall(SYS_gettid)); }

#else

#define capio_realpath realpath

#ifdef __APPLE__
/**
 * Return the thread identifier of the calling thread.
 *
 * @return Thread identifier of the calling thread.
 */
inline pid_t capio_tid() noexcept {
    std::uint64_t tid = 0;
    pthread_threadid_np(nullptr, &tid);
    return static_cast<pid_t>(tid);
}
#else
#define capio_syscall syscall

// The gettid function was introduced in glibc v2.30.
#if defined(__GLIBC__) && (__GLIBC__ == 2 && __GLIBC_MINOR__ < 30)
inline pid_t gettid() noexcept { return static_cast<pid_t>(::syscall(SYS_gettid)); }
#endif

/**
 * Return the thread identifier of the calling thread.
 *
 * @return Thread identifier of the calling thread.
 */
inline pid_t capio_tid() noexcept { return static_cast<pid_t>(::syscall(SYS_gettid)); }
#endif

#endif // __CAPIO_POSIX

#endif // CAPIO_COMMON_SYSCALL_HPP
