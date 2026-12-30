/**
 * @file capio_close.hpp
 * @brief Handler declarations for descriptor-closing system calls (close and close_range).
 */

#ifndef CAPIO_POSIX_HANDLERS_CAPIO_CLOSE_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_CLOSE_HPP

#include "utils/types.hpp"

/**
 * @brief Handler for system calls that close descriptors: close and close_range.
 *
 * Invoked by CapioSyscallAdapter after extracting raw syscall arguments. Coordinates with
 * FileDescriptorTable, ClientRequests, and thread caches before and after the kernel closes the
 * underlying descriptors. Each member returns a CPResult_t: the syscall result, a negated errno,
 * or CAPIO_TO_KERNEL when no CAPIO descriptor is affected.
 */
class CapioClose {
  public:
    /**
     * @brief Handle close(2) on a CAPIO descriptor.
     *
     * In the memory variant, flushes the write cache and drops read-cache lines for @p fd before
     * closing. In both variants, the kernel closes the descriptor first (so filesystem writeback
     * errors, e.g. on NFS, are observed before commit) and then the server is notified through
     * ClientRequests::close(); EINTR is treated as a successful close because Linux still closes
     * the descriptor.
     *
     * @param fd The file descriptor to close.
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL if @p fd is not
     * tracked in FileDescriptorTable.
     */
    static CPResult_t close(const int fd);

    /**
     * @brief Handle close_range(2) when the range includes one or more CAPIO descriptors.
     *
     * Because the kernel discards individual close errors during close_range, CAPIO captures or
     * flushes pending state beforehand unless CLOSE_RANGE_CLOEXEC is set: the memory variant
     * flushes its write and read caches, while the FS variant flushes each affected descriptor via
     * ProcessState::flushFd(). After the kernel runs close_range, the server is notified of each
     * closed file descriptor.
     *
     * @param first The lowest descriptor number in the inclusive range.
     * @param last The highest descriptor number in the inclusive range.
     * @param flags close_range flags; CLOSE_RANGE_CLOEXEC marks descriptors close-on-exec instead
     * of closing them.
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL if no tracked CAPIO
     * descriptor falls within [@p first, @p last].
     */
    static CPResult_t closeRange(const unsigned first, const unsigned last, const unsigned flags);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_CLOSE_HPP
