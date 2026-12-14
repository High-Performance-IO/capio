#ifndef CAPIO_POSIX_UTILS_PROCESS_STATE_HPP
#define CAPIO_POSIX_UTILS_PROCESS_STATE_HPP

#include <atomic>
#include <filesystem>
#include <string>

#include <sys/stat.h>
#include <sys/types.h>

#include "utils/file_descriptor_table.hpp"

/**
 * What CAPIO keeps for a process: its descriptor table, its current directory and its umask, and
 * the app name. The library makes one object when it starts, keeps it in process_state, and reaches
 * the table through fd_table, which points into it.
 */
class ProcessState {
    /// The umask of the process, which the memory variant applies to the files it creates. It is
    /// kept here because it can only be read by changing it, which other threads would see: it is
    /// read once, before there are threads, and then followed through the calls to umask(2)
    std::atomic<mode_t> _umask{S_IWGRP | S_IWOTH};
    /// The current directory, which differs from the one of the kernel in a CAPIO directory
    std::filesystem::path _currentDir;
    FileDescriptorTable _fdTable; ///< the CAPIO files of the process

  public:
    /**
     * Read the umask and the current directory, make the descriptor table, and point fd_table to
     * it. The caller keeps the object in process_state.
     *
     * @param tid the thread that started the program: its table is the one it had before an exec,
     * if the program started with one. -1 for an empty table.
     */
    explicit ProcessState(const long tid = -1);

    ProcessState(const ProcessState &)            = delete;
    ProcessState &operator=(const ProcessState &) = delete;

    /**
     * Destroy the table, and clear fd_table and process_state if they are on this object.
     */
    ~ProcessState();

    /**
     * @return CAPIO_APP_NAME, or the default app name if it is not set
     */
    static const char *appName();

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
     * The permissions a new file or directory gets when a program asks for @p mode, as the kernel
     * computes them: without the bits of the umask. For the memory variant, where the kernel does
     * not make the file and the server keeps the permissions that the client sends.
     *
     * @param mode the mode given to open, creat or mkdir
     * @return the permission bits of @p mode that the umask does not remove
     */
    [[nodiscard]] mode_t applyUmask(const mode_t mode) const;

    /**
     * Keep the umask that the process has set.
     *
     * @param mask the new mask
     * @return nothing
     */
    void setUmask(const mode_t mask);
};

/// @brief The state of the process, nullptr until it is made
inline ProcessState *process_state = nullptr;

#endif // CAPIO_POSIX_UTILS_PROCESS_STATE_HPP
