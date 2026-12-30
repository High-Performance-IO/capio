/**
 * @file syscall.hpp
 * @brief Thread-ID lookup, interception-suspension helpers, and build-variant selector macros
 * (`MEMORY_MODE` and `FS_MODE`) shared across CAPIO.
 */
#ifndef CAPIO_COMMON_SYSCALL_HPP
#define CAPIO_COMMON_SYSCALL_HPP

#include <cstdlib>
#include <sys/syscall.h>
#include <unistd.h>

#include "common/platform.hpp"

#ifdef __CAPIO_POSIX

#include "utils/kernel.hpp"

/**
 * @brief Return the calling thread's kernel ID without re-entering intercepted system calls.
 *
 * Delegates to `Kernel::gettid()` so `capio/common` and the POSIX handler classes do not depend on
 * `libsyscall_intercept`.
 *
 * @return Calling thread ID.
 */
inline long capio_gettid() { return Kernel::gettid(); }

/// @brief Per-thread flag that temporarily disables CAPIO syscall interception when `true`.
inline thread_local bool syscall_no_intercept_flag = false;

/**
 * @brief Call `realpath(3)` while suspending CAPIO syscall interception on the current thread.
 *
 * @param path Input path to canonicalize.
 * @param resolved Optional output buffer of at least `PATH_MAX` bytes, or `nullptr` to allocate.
 * @return Pointer to the resolved canonical path, or `nullptr` on failure.
 */
inline char *syscall_no_intercept_realpath(const char *path, char *resolved) {
    syscall_no_intercept_flag = true;
    char *res                 = realpath(path, resolved);
    syscall_no_intercept_flag = false;
    return res;
}

/// @brief Alias for `realpath` that bypasses CAPIO interception in the POSIX library.
#define capio_realpath syscall_no_intercept_realpath

/**
 * @name POSIX library build-variant macros
 * `MEMORY_MODE(...)` compiles its argument block only in `libcapio_posix.so` (where files live in
 * server memory), and `FS_MODE(...)` only in `libcapio_posix_fs.so` (where files live on disk and
 * CAPIO coordinates streaming/commits). The inactive macro expands to nothing.
 * @{
 */
#if CAPIO_MEM_STREAM
/// @brief Code compiled only into the memory-streaming library (`libcapio_posix.so`).
#define MEMORY_MODE(...) __VA_ARGS__
/// @brief Code compiled only into the file-system-streaming library (`libcapio_posix_fs.so`).
#define FS_MODE(...)
#else
/// @brief Code compiled only into the memory-streaming library (`libcapio_posix.so`).
#define MEMORY_MODE(...)
/// @brief Code compiled only into the file-system-streaming library (`libcapio_posix_fs.so`).
#define FS_MODE(...) __VA_ARGS__
#endif
/// @}
#else
/**
 * @brief Return the calling thread's kernel ID via a direct `SYS_gettid` system call.
 *
 * On macOS, `common/platform.hpp` redirects `syscall()` to `macos_syscall()`, which returns the
 * thread ID from `pthread_threadid_np`.
 *
 * @return Calling thread ID.
 */
inline long capio_gettid() { return syscall(SYS_gettid); }

/// @brief Direct alias for `realpath(3)` in non-intercepted builds.
#define capio_realpath realpath
#endif

// The gettid function has been introduced in glibc v2.30
#if __GLIBC__ == 2 && __GLIBC_MINOR__ < 30
#define gettid() capio_gettid()
#endif

#endif // CAPIO_COMMON_SYSCALL_HPP
