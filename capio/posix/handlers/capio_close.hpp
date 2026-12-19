#ifndef CAPIO_POSIX_HANDLERS_CAPIO_CLOSE_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_CLOSE_HPP

#include <sys/syscall.h>

#include "utils/types.hpp"

/**
 * What CAPIO does for the system calls that close descriptors: close and close_range. Each member
 * returns CAPIO_TO_KERNEL for a descriptor that is not a CAPIO one, so that the kernel runs the
 * call; otherwise it returns what the call returns, or the negated errno.
 *
 * The members do not read the arguments of a system call: CapioSyscallAdapter does that.
 */
class CapioClose {
  public:
    /**
     * close of a CAPIO descriptor. The kernel closes it, then the server is told, so that the
     * number may be reused by another thread only after that. The write cache is flushed first, and
     * the read cache drops the lines of the descriptor.
     *
     * @param fd the descriptor
     * @return the result of the close, or CAPIO_TO_KERNEL if @p fd is not a CAPIO descriptor
     */
    static CPResult_t close(const int fd);

    /**
     * close_range on CAPIO descriptors, io_uring rings included. Unless the descriptors are only
     * marked close-on-exec, the errors the kernel drops are got first: the FS variant flushes the
     * descriptors, the memory variant sends its caches to the server. Then the descriptors are
     * closed, and the server is told.
     *
     * @param first the first descriptor of the range
     * @param last the last descriptor of the range
     * @param flags CLOSE_RANGE_CLOEXEC marks the descriptors close-on-exec instead of closing them
     * @return the result of the call, or CAPIO_TO_KERNEL if the range holds no CAPIO descriptor
     */
    static CPResult_t closeRange(const unsigned first, const unsigned last, const unsigned flags);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_CLOSE_HPP
