/**
 * @file capio_descriptor.hpp
 * @brief Handler declarations for descriptor duplication and control (dup, dup2, dup3, fcntl).
 */

#ifndef CAPIO_POSIX_HANDLERS_CAPIO_DESCRIPTOR_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_DESCRIPTOR_HPP

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

/**
 * @brief Handler for descriptor duplication and control syscalls: dup, dup2, dup3, and fcntl.
 *
 * Invoked by CapioSyscallAdapter after extracting raw syscall arguments (closing is handled by
 * CapioClose). Operates on all entries tracked in FileDescriptorTable (both CAPIO files and other
 * DescriptorObject instances such as CapioRing), notifying the server through ClientRequests only
 * for CAPIO files.
 *
 * In the memory variant, CAPIO answers file-control queries (status flags, advisory locks, leases,
 * notifications, read/write hints) from client-side state while delegating duplicating commands,
 * F_SETFD, and signal-ownership commands to Kernel. In the FS variant, CAPIO tracks duplicated
 * descriptors and F_SETFD close-on-exec changes while letting the kernel handle all other fcntl
 * commands on real file descriptors.
 *
 * Each public member returns a CPResult_t: the syscall result, a negated errno, or
 * CAPIO_TO_KERNEL when the call does not affect a CAPIO descriptor (or is left to the kernel in
 * the FS variant).
 */
class CapioDescriptor {
  private:
    /**
     * @brief Bitmask of file status flags modifiable via F_SETFL.
     *
     * Access mode and file creation flags remain unchanged, matching Linux kernel semantics.
     */
    static constexpr int setflMask = O_APPEND | O_ASYNC | O_DIRECT | O_NOATIME | O_NONBLOCK;

  public:
    /**
     * @brief Handle dup2(2) and dup3(2), duplicating @p fd onto @p fd2.
     *
     * If @p fd2 is already a tracked CAPIO descriptor and @p fd is open, flushes caches (memory
     * variant) or flushes @p fd2 via ProcessState::flushFd() (FS variant) before the kernel
     * silently closes @p fd2. After Kernel::dup2() or Kernel::dup3() succeeds, removes @p fd2 from
     * FileDescriptorTable (reporting its close to the server if it was a CAPIO file) and duplicates
     * @p fd onto @p fd2 in FileDescriptorTable (notifying the server if @p fd is a CAPIO file).
     *
     * @param fd The existing descriptor to duplicate.
     * @param fd2 The target descriptor number.
     * @param flags Flags for dup3 (e.g., O_CLOEXEC), or 0 for dup2.
     * @param is_dup3 True when handling dup3, false when handling dup2.
     * @return @p fd2 on success, a negated errno on failure, or CAPIO_TO_KERNEL if @p fd equals
     * @p fd2 or neither descriptor is tracked by CAPIO.
     */
    static CPResult_t dupOnto(const int fd, const int fd2, const int flags, const bool is_dup3);

    /**
     * @brief Access the process-local map of F_SET_RW_HINT values keyed by CAPIO file path.
     *
     * Because the Linux kernel stores read/write hints per inode, CAPIO keeps them per path so
     * every descriptor referencing the same file observes the same hint.
     *
     * @return Reference to the map from CAPIO path to write-lifetime hint value.
     */
    static std::unordered_map<std::string, uint64_t> &rwHints();

    /**
     * @brief Duplicate a tracked CAPIO descriptor onto the lowest available number >= @p min_fd.
     *
     * Delegates allocation of the new descriptor number to Kernel::fcntl() with F_DUPFD or
     * F_DUPFD_CLOEXEC, mirrors the duplicate in FileDescriptorTable, and notifies the server via
     * ClientRequests::dup() when @p fd refers to a CAPIO file.
     *
     * @param fd The tracked descriptor to duplicate.
     * @param min_fd The minimum descriptor number for the duplicate.
     * @param is_cloexec True to set FD_CLOEXEC (F_DUPFD_CLOEXEC), false for F_DUPFD.
     * @return The new descriptor number on success, or a negated errno on failure.
     */
    static long fcntlDupFd(int fd, int min_fd, bool is_cloexec);

    /**
     * @brief Validate and handle POSIX and OFD advisory lock commands on a CAPIO file descriptor.
     *
     * Because memory-variant CAPIO files have no shared kernel inode, locks are not enforced
     * across processes: lock acquisition succeeds after argument validation and lock queries
     * report the range as unlocked (F_UNLCK).
     *
     * @param fd The CAPIO file descriptor.
     * @param cmd One of F_GETLK, F_SETLK, F_SETLKW, or their F_OFD_* counterparts.
     * @param lock Pointer to the flock structure describing the lock; F_GETLK/F_OFD_GETLK sets
     * lock->l_type to F_UNLCK.
     * @return 0 on success, or a negated errno (-EFAULT for a null @p lock, -EINVAL for an
     * invalid l_whence, l_type, or non-zero OFD l_pid, -EBADF if the descriptor's access mode
     * disallows the requested lock type).
     */
    static long fcntlLock(int fd, int cmd, struct flock *lock);

    /**
     * @brief Handle dup(2) on a tracked CAPIO descriptor.
     *
     * In the memory variant, allocates a fresh /dev/null placeholder descriptor for a CAPIO file
     * or calls Kernel::dup() for other tracked objects (such as CapioRing). In the FS variant,
     * always calls Kernel::dup(). Records the duplicate in FileDescriptorTable (sharing the file
     * offset) and notifies the server via ClientRequests::dup() for CAPIO files.
     *
     * @param fd The file descriptor to duplicate.
     * @return The new descriptor number on success, a negated errno on failure, or
     * CAPIO_TO_KERNEL if @p fd is not tracked in FileDescriptorTable.
     */
    static CPResult_t dup(const int fd);

    /**
     * @brief Handle fcntl(2) on a tracked CAPIO descriptor.
     *
     * In the FS variant, handles F_DUPFD and F_DUPFD_CLOEXEC via fcntlDupFd(), mirrors F_SETFD
     * close-on-exec changes in FileDescriptorTable, and returns CAPIO_TO_KERNEL for all other
     * commands. In the memory variant, handles F_DUPFD/F_DUPFD_CLOEXEC, F_GETFD/F_SETFD,
     * F_GETFL/F_SETFL, advisory locks, signal ownership (forwarded to Kernel::fcntl()), leases,
     * F_NOTIFY, F_DUPFD_QUERY, pipe-size and seal rejections, and F_GET_RW_HINT/F_SET_RW_HINT;
     * unsupported commands return -EINVAL.
     *
     * @param fd The file descriptor.
     * @param cmd The fcntl command (e.g., F_GETFL, F_SETFD, F_DUPFD).
     * @param arg Command-specific integer or pointer argument cast to long.
     * @return The command result on success, a negated errno on failure, or CAPIO_TO_KERNEL if
     * @p fd is not tracked (or if the kernel should run the command).
     */
    static CPResult_t fcntl(const int fd, const int cmd, const long arg);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_DESCRIPTOR_HPP
