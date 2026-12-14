#ifndef CAPIO_POSIX_UTILS_CAPIO_PROCESS_STATE_HPP
#define CAPIO_POSIX_UTILS_CAPIO_PROCESS_STATE_HPP

#include <atomic>
#include <filesystem>
#include <string>

#include <sys/stat.h>
#include <sys/types.h>

#include "utils/file_descriptor_table.hpp"

/**
 * What CAPIO keeps for a process: its descriptor table, its current directory and its umask, and
 * what it reads from the environment (CAPIO_DIR, the app name). It also resolves the paths of the
 * system calls. The library makes one object when it starts, and reaches it through process_state,
 * and reaches the table through fd_table, which points into it.
 *
 * The members that only need CAPIO_DIR are static, and can be called with no object.
 */
class CapioProcessState {
    /// The umask of the process, which the memory variant applies to the files it creates. It is
    /// kept here because it can only be read by changing it, which other threads would see: it is
    /// read once, before there are threads, and then followed through the calls to umask(2)
    std::atomic<mode_t> _umask{S_IWGRP | S_IWOTH};
    /// The current directory, which differs from the one of the kernel in a CAPIO directory
    std::filesystem::path _currentDir;
    FileDescriptorTable _fdTable; ///< the CAPIO files of the process

  public:
    /**
     * Read the umask and the current directory, make the descriptor table, and point process_state
     * and fd_table to them.
     *
     * @param tid the thread that started the program: its table is the one it had before an exec,
     * if the program started with one. -1 for an empty table.
     */
    explicit CapioProcessState(const long tid = -1);

    CapioProcessState(const CapioProcessState &)            = delete;
    CapioProcessState &operator=(const CapioProcessState &) = delete;

    /**
     * Destroy the table, and clear the pointers that are on it and on this object.
     */
    ~CapioProcessState();

    /**
     * The CAPIO_DIR of this process, read once: the mount point of the virtual file system that the
     * server sees, whose "/" it is. Empty if CAPIO_DIR is not set: then no path is CAPIO's, and the
     * library leaves every system call to the kernel.
     *
     * The memory variant does not need the directory to exist: if it does, it is resolved like the
     * paths the process gets from the kernel, otherwise it is only made absolute. The FS variant
     * keeps its files there, so the directory must exist.
     *
     * @return CAPIO_DIR, or an empty path
     */
    static const std::filesystem::path &capioDir();

    /**
     * @return CAPIO_APP_NAME, or the default app name if it is not set
     */
    static const char *appName();

    /**
     * @param path_1 a directory
     * @param path_2 a path
     * @return whether @p path_2 is @p path_1 or is inside it
     */
    static bool isPrefix(const std::filesystem::path &path_1, const std::filesystem::path &path_2);

    /**
     * @param path the path to check
     * @return whether @p path is CAPIO_DIR
     */
    static bool isCapioDir(const std::filesystem::path &path);

    /**
     * @param path the path to check
     * @return whether @p path is CAPIO_DIR or is inside it
     */
    static bool isCapioPath(const std::filesystem::path &path);

    /**
     * The name the server knows a CAPIO path by: its place in the virtual file system whose "/" is
     * CAPIO_DIR, e.g. "/d/f" for CAPIO_DIR/d/f and "/" for CAPIO_DIR. The same file has the same
     * name on every node, wherever CAPIO_DIR is mounted.
     *
     * @param path a normalized CAPIO path
     * @return the name of @p path
     */
    static std::string virtualPath(const std::filesystem::path &path);

    /**
     * The form in which CAPIO registers a path: "d/.", "d/" and "d/x/.." all name the directory
     * that mkdir registered as "d", as realpath would return for a path on disk.
     *
     * @param path the path
     * @return @p path without ".", ".." and trailing slashes
     */
    static std::filesystem::path normalPath(const std::filesystem::path &path);

    /**
     * @param dirfd a descriptor
     * @return whether @p dirfd is a directory, false also if it is not an open descriptor
     */
    static bool isDirectory(const int dirfd);

    /**
     * FS variant: tell the server the descriptors that a child got with fork, as the server knows
     * them by process and they are new to it. They do not make the child a producer, as it did not
     * create them.
     *
     * Run by fork in the child, as a handler of pthread_atfork registered after the one of the
     * table (FileDescriptorTable::protectAcrossFork), and not in ThreadContext::cloneChild: that
     * hook runs before the handlers, when the table is still locked by the fork.
     *
     * @return nothing
     */
    static void announceInheritedDescriptorsFs();

    /**
     * @return the current directory
     */
    [[nodiscard]] const std::filesystem::path &currentDir() const;

    /**
     * Change the current directory.
     *
     * @param cwd the new current directory
     * @return nothing
     */
    void setCurrentDir(const std::filesystem::path &cwd);

    /**
     * @param pathname a path
     * @return @p pathname as an absolute path: a CAPIO path is resolved lexically, another by the
     * kernel. Empty if a relative path does not resolve.
     */
    [[nodiscard]] std::filesystem::path posixRealpath(const std::filesystem::path &pathname) const;

    /**
     * @param path a path
     * @return the absolute path of @p path
     */
    [[nodiscard]] std::filesystem::path absolute(const std::filesystem::path &path) const;

    /**
     * @param dirfd a descriptor of a directory, or AT_FDCWD
     * @return the path of @p dirfd, empty if it cannot be found
     */
    [[nodiscard]] std::filesystem::path dirPath(const int dirfd) const;

    /**
     * FS variant: flush what was written through @p fd to the file system, as close(2) does,
     * without closing @p fd. For the descriptors that the kernel closes without a close(2) whose
     * result CAPIO sees: at the exit, under dup2/dup3 and close_range.
     *
     * On a network file system such as NFS, close is when the data of a file is sent to the file
     * server, and when a full disk or a quota is reported. A consumer on another node sees only the
     * data flushed before it opens the file. So:
     * - at the exit, CAPIO announces the closes before the kernel makes them: without this flush,
     *   the server could commit a file whose data is still in the cache of the producer's node;
     * - under dup2 and close_range the kernel flushes too, before CAPIO announces the close, but it
     *   drops the error: the flush gets it, so that the server knows that data was lost.
     *
     * It closes a copy of @p fd, which flushes like a close of @p fd itself. If no descriptor is
     * free for the copy, it syncs the data instead, which is slower but flushes too. Nothing to
     * flush for a read-only descriptor.
     *
     * @param fd a descriptor of the table
     * @return the error of the flush, 0 if none
     */
    [[nodiscard]] long flushFd(const int fd) const;

    /**
     * @param mode the mode asked for a new file
     * @return the permissions of a file created with @p mode
     */
    [[nodiscard]] mode_t creationMode(const mode_t mode) const;

    /**
     * Keep the umask that the process has set.
     *
     * @param mask the new mask
     * @return nothing
     */
    void setUmask(const mode_t mask);
};

/// @brief The state of the process, nullptr until it is made
inline CapioProcessState *process_state = nullptr;

#endif // CAPIO_POSIX_UTILS_CAPIO_PROCESS_STATE_HPP
