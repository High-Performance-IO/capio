/**
 * @file capio_write.hpp
 * @brief Handler declarations for write system calls (write and writev).
 */

#ifndef CAPIO_POSIX_HANDLERS_CAPIO_WRITE_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_WRITE_HPP

#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

/**
 * @brief Handler for write system calls: write and writev.
 *
 * Invoked by CapioSyscallAdapter after extracting raw syscall arguments (and by CapioUring for
 * write SQEs). In the memory variant, CAPIO validates descriptor write permissions, handles
 * O_APPEND positioning via ClientRequests::seekEnd(), and buffers data into the thread's write
 * cache. In the FS variant, files reside on the host filesystem, so both methods immediately
 * return CAPIO_TO_KERNEL.
 *
 * Each public member returns a CPResult_t: bytes written, a negated errno, or CAPIO_TO_KERNEL.
 */
class CapioWrite {
  public:
    /**
     * @brief Handle write(2) at the current file offset.
     *
     * In the memory variant, checks that @p fd is a writable CAPIO file (not O_PATH and opened
     * O_WRONLY or O_RDWR), terminates via ERR_EXIT if @p count exceeds SSIZE_MAX, seeks to the
     * current server-side end of file when O_APPEND is set and @p count > 0, and writes through
     * the write cache. In the FS variant, always returns CAPIO_TO_KERNEL.
     *
     * @param fd The file descriptor.
     * @param buffer Source buffer containing the bytes to write.
     * @param count Number of bytes to write.
     * @return @p count on success, a negated errno (-EBADF if not writable, -EIO if O_APPEND
     * seekEnd fails), or CAPIO_TO_KERNEL if @p fd is not a CAPIO file or in the FS variant.
     */
    static CPResult_t write(int fd, const void *buffer, off64_t count);

    /**
     * @brief Handle writev(2) at the current file offset.
     *
     * In the memory variant, validates that @p fd is a writable CAPIO file and writes each
     * non-empty entry in @p iov sequentially via write(), returning the partial byte count if an
     * error occurs after at least one byte was written. In the FS variant, always returns
     * CAPIO_TO_KERNEL.
     *
     * @param fd The file descriptor.
     * @param iov Array of gather buffers written in order.
     * @param iovcnt Number of entries in @p iov.
     * @return Total bytes written on success, a negated errno (-EBADF, -EIO), or CAPIO_TO_KERNEL
     * if @p fd is not a CAPIO file or in the FS variant.
     */
    static CPResult_t writev(int fd, const struct iovec *iov, int iovcnt);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_WRITE_HPP
