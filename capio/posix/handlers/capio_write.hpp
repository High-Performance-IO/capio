#ifndef CAPIO_POSIX_HANDLERS_CAPIO_WRITE_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_WRITE_HPP

#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

/**
 * What CAPIO does for the system calls that write: write and writev.
 *
 * In the memory variant CAPIO takes the data of its files, through the write cache. In the FS
 * variant the files are on the file system, so the kernel runs the call.
 *
 * The members do not read the arguments of a system call: CapioSyscallAdapter does that.
 */
class CapioWrite {
  public:
    /**
     * write, at the file offset.
     *
     * @param fd the descriptor
     * @param buffer the bytes to write
     * @param count how many bytes to write
     * @return @p count, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t write(int fd, const void *buffer, off64_t count);

    /**
     * writev, at the file offset.
     *
     * @param fd the descriptor
     * @param iov the buffers, written in order
     * @param iovcnt how many buffers there are
     * @return the bytes written, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t writev(int fd, const struct iovec *iov, int iovcnt);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_WRITE_HPP
