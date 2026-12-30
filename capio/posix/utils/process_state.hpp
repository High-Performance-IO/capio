/**
 * @file process_state.hpp
 * @brief Process-wide CAPIO state (`ProcessState`) owning `FileDescriptorTable`, working
 * directory, umask, and FS-variant flush/inheritance helpers.
 */
#ifndef CAPIO_POSIX_UTILS_PROCESS_STATE_HPP
#define CAPIO_POSIX_UTILS_PROCESS_STATE_HPP

#include <atomic>
#include <filesystem>
#include <string>

#include <sys/stat.h>
#include <sys/types.h>

#include "utils/file_descriptor_table.hpp"

/**
 * @brief Process-wide state maintained by `capio/posix`: descriptor table, current working
 * directory, umask, and application name.
 *
 * One instance is allocated during library initialization (`init()`), stored in `process_state`,
 * and its internal `FileDescriptorTable` is exposed via `fd_table`.
 */
class ProcessState {
    /// @brief Cached process umask applied when the memory variant creates files or directories.
    /// Read once before threads are spawned (since reading via `umask(2)` temporarily modifies it)
    /// and kept up to date by intercepted `umask(2)` calls.
    std::atomic<mode_t> _umask{S_IWGRP | S_IWOTH};
    /// @brief Logical working directory (differs from kernel CWD after `chdir` into `CAPIO_DIR`).
    std::filesystem::path _currentDir;
    FileDescriptorTable _fdTable; ///< Process-wide table of open CAPIO descriptors.

  public:
    /**
     * @brief Initialize process umask, working directory, and descriptor table.
     *
     * Queries the initial umask and working directory via `Kernel::umask()` and `Kernel::getcwd()`.
     * Does not assign `process_state` or `fd_table`; the caller assigns those globals explicitly.
     *
     * @param tid Thread/process ID used to load an `exec` snapshot into `_fdTable`, or `-1` to
     * start with an empty descriptor table.
     */
    explicit ProcessState(const long tid = -1);

    /// @brief Non-copyable because `ProcessState` owns the process descriptor table.
    ProcessState(const ProcessState &)            = delete;
    /// @brief Non-assignable because `ProcessState` owns the process descriptor table.
    ProcessState &operator=(const ProcessState &) = delete;

    /**
     * @brief Return a reference to the process's `FileDescriptorTable`.
     *
     * @return Reference to `_fdTable`.
     */
    FileDescriptorTable &getFdTable();

    /**
     * @brief Return the application name (`CAPIO_APP_NAME` or `CAPIO_DEFAULT_APP_NAME`).
     *
     * Cached once in an intentionally leaked `std::string` so subsequent environment mutations and
     * static destruction during process exit cannot invalidate the returned pointer.
     *
     * @return NUL-terminated application name string.
     */
    static const char *appName();

    /**
     * @brief FS variant: register all inherited CAPIO file descriptors with the server after
     * `fork()`.
     *
     * Because the FS server tracks descriptors per process, a forked child sends
     * `CAPIO_REQUEST_CREATE_FS` with `CAPIO_FS_NOT_PRODUCED` for every `FileObject` in `fd_table`
     * (skipping non-file descriptors such as `CapioRing`). Called by `ThreadContext::settle()`
     * immediately after `ThreadContext::initialize()` on the child's first CAPIO-handled system
     * call, once both the malloc lock and `FileDescriptorTable` lock are free.
     */
    static void announceInheritedDescriptorsFs();

    /**
     * @brief Return the process's logical current working directory.
     *
     * @return Reference to `_currentDir`.
     */
    [[nodiscard]] const std::filesystem::path &currentDir() const;

    /**
     * @brief Update the process's logical current working directory.
     *
     * @param cwd New normalized working directory path.
     */
    void setCurrentDir(const std::filesystem::path &cwd);

    /**
     * @brief FS variant: flush buffered writes on @p fd to the file system without closing @p fd.
     *
     * Used before operations where the kernel closes a descriptor without a `close(2)` return
     * value visible to CAPIO (`exit`/`exit_group`, `dup2`/`dup3` replacing an open target, and
     * `close_range`). On network file systems such as NFS, `close(2)` flushes dirty pages and
     * surfaces quota or space errors:
     * - at process exit, CAPIO announces closes before the kernel closes descriptors, so without
     *   flushing first the server could commit a file whose data is still cached locally;
     * - under `dup2`/`dup3` and `close_range`, the kernel discards flush errors, whereas flushing
     *   first lets CAPIO report write-back failures to the server.
     *
     * Implemented by duplicating @p fd via `Kernel::dup()` and closing the copy via
     * `Kernel::close()` (falling back to `Kernel::fdatasync(fd)` if `dup` fails). No-op for
     * read-only descriptors and non-file objects.
     *
     * @param fd Descriptor number in `_fdTable`.
     * @return Positive errno value on flush error (excluding `EINTR`), or `0` on success.
     */
    [[nodiscard]] long flushFd(const int fd) const;

    /**
     * @brief Compute effective creation permissions by masking @p mode against the cached umask.
     *
     * Used by the memory variant (where the kernel does not create the file) to preserve special
     * mode bits (`07000`) while clearing bits present in `_umask`.
     *
     * @param mode Mode argument passed to `open`, `creat`, or `mkdir`.
     * @return Effective mode bits (`mode & 07777 & ~_umask`).
     */
    [[nodiscard]] mode_t applyUmask(const mode_t mode) const;

    /**
     * @brief Record a new process umask (masked to `0777`).
     *
     * @param mask New umask passed to `umask(2)`.
     */
    void setUmask(const mode_t mask);
};

/**
 * @brief Process-wide pointer to the `ProcessState` instance.
 *
 * `nullptr` until allocated during library initialization (`init()`).
 */
inline ProcessState *process_state = nullptr;

#endif // CAPIO_POSIX_UTILS_PROCESS_STATE_HPP
