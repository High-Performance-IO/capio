/**
 * @file capio_open.hpp
 * @brief Handler declarations for file-opening system calls (creat, open, openat).
 */

#ifndef CAPIO_POSIX_HANDLERS_CAPIO_OPEN_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_OPEN_HPP

#include <string_view>

#include <sys/types.h>

#include "utils/types.hpp"

/**
 * @brief Handler for file-opening system calls: creat, open, and openat.
 *
 * Invoked by CapioSyscallAdapter after extracting raw syscall arguments. Resolves paths through
 * PathResolver and handles files under CAPIO_DIR via FileDescriptorTable, ClientRequests, and
 * Kernel. Each public member returns a CPResult_t: the new file descriptor, a negated errno, or
 * CAPIO_TO_KERNEL for paths outside CAPIO's scope.
 */
class CapioOpen {
  private:
    /**
     * @brief Shared implementation of creat, open, and openAt.
     *
     * Resolves relative paths against @p dirfd (or CAPIO's working directory for AT_FDCWD) and
     * normalizes the result. For paths under CAPIO_DIR:
     * - Memory variant: allocates a /dev/null placeholder descriptor via Kernel::openAt()
     *   (preserving O_CLOEXEC), sends createExclusive/create/open (with umask applied) and
     *   optional truncate requests to the server, registers the descriptor in FileDescriptorTable
     *   (adding O_LARGEFILE when O_DIRECTORY is set), and seeks to the end when O_APPEND is set.
     * - FS variant: checks ClientRequests::openFs() when opening without O_CREAT, opens the real
     *   file via Kernel::openAt(), registers the descriptor in FileDescriptorTable, and announces
     *   it to the server via ClientRequests::createFs() as produced (if created or writable) or
     *   not produced.
     *
     * @param dirfd Base directory descriptor for a relative @p pathname, or AT_FDCWD.
     * @param pathname Path to open, NUL-terminated.
     * @param flags Open flags (O_CREAT, O_EXCL, O_TRUNC, O_APPEND, O_CLOEXEC, etc.).
     * @param mode Permission bits used when creating a file, before applying the process umask.
     * @return The new file descriptor on success, a negated errno on failure (e.g., -EEXIST,
     * -ENOENT, -EIO), or CAPIO_TO_KERNEL if the path is forbidden, unresolvable, outside
     * CAPIO_DIR, or excluded by the server.
     */
    static CPResult_t _open(int dirfd, const std::string_view &pathname, int flags, mode_t mode);

  public:
    /**
     * @brief Handle creat(2), delegating to _open() with AT_FDCWD and O_CREAT | O_WRONLY | O_TRUNC.
     *
     * @param pathname File path to create or truncate, NUL-terminated.
     * @param mode Permission bits for the created file, before applying the process umask.
     * @return The new file descriptor, a negated errno, or CAPIO_TO_KERNEL for a non-CAPIO path.
     */
    static CPResult_t creat(const std::string_view &pathname, mode_t mode);

    /**
     * @brief Handle open(2), delegating to _open() with AT_FDCWD.
     *
     * @param pathname File path to open, NUL-terminated.
     * @param flags Open flags.
     * @param mode Permission bits used when creating a file, before applying the process umask.
     * @return The new file descriptor, a negated errno, or CAPIO_TO_KERNEL for a non-CAPIO path.
     */
    static CPResult_t open(const std::string_view &pathname, int flags, mode_t mode);

    /**
     * @brief Handle openat(2), delegating to _open().
     *
     * @param dirfd Base directory descriptor for a relative @p pathname, or AT_FDCWD.
     * @param pathname File path to open, NUL-terminated.
     * @param flags Open flags.
     * @param mode Permission bits used when creating a file, before applying the process umask.
     * @return The new file descriptor, a negated errno, or CAPIO_TO_KERNEL for a non-CAPIO path.
     */
    static CPResult_t openAt(int dirfd, const std::string_view &pathname, int flags, mode_t mode);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_OPEN_HPP
