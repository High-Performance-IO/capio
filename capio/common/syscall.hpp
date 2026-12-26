#ifndef CAPIO_COMMON_SYSCALL_HPP
#define CAPIO_COMMON_SYSCALL_HPP

#include <sys/syscall.h>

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
#else
#ifdef __APPLE__
/**
 * Stand-in for SYS_gettid, the only system call of the shared and server code: macOS gives that
 * number another meaning.
 *
 * @return Thread identifier of the calling thread.
 */
inline long capio_syscall(long) noexcept { return gettid(); }
#else
#define capio_syscall syscall
#endif
#define capio_realpath realpath
#endif

// The gettid function has been introduced in glibc v2.30
#if __GLIBC__ == 2 && __GLIBC_MINOR__ < 30
#define gettid() capio_syscall(SYS_gettid)
#endif

#endif // CAPIO_COMMON_SYSCALL_HPP
