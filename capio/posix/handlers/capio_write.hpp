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
 * The members do not read the arguments of a system call: an entry point extracts and casts them.
 */
class CapioWrite {
  public:
    /**
     * write, at the file offset.
     *
     * @param fd the descriptor
     * @param buffer the bytes to write
     * @param count how many bytes to write
     * @param tid the thread that made the call
     * @return @p count, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t write(int fd, const void *buffer, off64_t count, long tid);

    /**
     * writev, at the file offset.
     *
     * @param fd the descriptor
     * @param iov the buffers, written in order
     * @param iovcnt how many buffers there are
     * @param tid the thread that made the call
     * @return the bytes written, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t writev(int fd, const struct iovec *iov, int iovcnt, long tid);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_WRITE_HPP
