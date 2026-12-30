/**
 * @file capio_read.hpp
 * @brief Handler declarations for read system calls (read, readv, pread, preadv, preadv2).
 */

#ifndef CAPIO_POSIX_HANDLERS_CAPIO_READ_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_READ_HPP

#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

/**
 * @brief Handler for read system calls: read, readv, pread, preadv, and preadv2.
 *
 * Invoked by CapioSyscallAdapter after extracting raw syscall arguments (and by CapioCopy,
 * CapioSeek, and CapioProcess via waitForDataFs() in the FS variant). In the memory variant,
 * CAPIO serves reads of CAPIO files from the thread's read cache and rejects unimplemented
 * positional reads (pread, preadv, preadv2) with CapioUnimplementedException. In the FS variant,
 * data reside on the host filesystem: CAPIO blocks until the required bytes or commit are
 * available and then returns CAPIO_TO_KERNEL so the kernel performs the read directly.
 *
 * Each syscall handler returns a CPResult_t: bytes read, a negated errno, or CAPIO_TO_KERNEL.
 */
class CapioRead {
  private:
    /**
     * @brief Handle read(2) in the memory variant from the read cache at the current file offset.
     *
     * Validates that @p fd is not O_PATH and was opened readable (O_RDONLY or O_RDWR).
     *
     * @param fd The file descriptor.
     * @param buffer Destination buffer receiving the read bytes.
     * @param count Maximum number of bytes to read.
     * @return The number of bytes read, a negated errno (-EBADF or cache error), or
     * CAPIO_TO_KERNEL if @p fd is not a CAPIO file.
     */
    static CPResult_t readMemory(int fd, void *buffer, off64_t count);

    /**
     * @brief Handle readv(2) in the memory variant by reading sequentially into each iovec entry.
     *
     * Validates access mode (-EBADF), @p iovcnt bounds (-EINVAL), and non-null @p iov (-EFAULT).
     * Returns the partial byte count if an error occurs after at least one byte was read.
     *
     * @param fd The file descriptor.
     * @param iov Array of scatter buffers filled in order.
     * @param iovcnt Number of entries in @p iov.
     * @return Total bytes read, a negated errno on failure, or CAPIO_TO_KERNEL if @p fd is not a
     * CAPIO file.
     */
    static CPResult_t readvMemory(int fd, const struct iovec *iov, int iovcnt);

    /**
     * @brief Handle read(2) in the FS variant by waiting for data and delegating to the kernel.
     *
     * @param fd The file descriptor.
     * @param buffer Destination buffer (unused; the kernel writes into it).
     * @param count Number of bytes requested.
     * @return Always CAPIO_TO_KERNEL after waitForDataFs() completes.
     */
    static CPResult_t readFs(int fd, void *buffer, off64_t count);

    /**
     * @brief Handle readv(2) in the FS variant by waiting for the combined length of @p iov.
     *
     * @param fd The file descriptor.
     * @param iov Array of scatter buffers.
     * @param iovcnt Number of entries in @p iov.
     * @return Always CAPIO_TO_KERNEL after waiting for iovLength(@p iov, @p iovcnt) bytes.
     */
    static CPResult_t readvFs(int fd, const struct iovec *iov, int iovcnt);

    /**
     * @brief Sum the byte lengths of a vectored I/O array with saturation at LLONG_MAX.
     *
     * @param iov Array of iovec buffers.
     * @param iovcnt Number of entries in @p iov.
     * @return The total length in bytes, clamped to LLONG_MAX on overflow.
     */
    static off64_t iovLength(const struct iovec *iov, int iovcnt);

  public:
    /**
     * @brief Handle read(2) at the current file offset.
     *
     * Dispatches to readMemory() in the memory variant or readFs() in the FS variant.
     *
     * @param fd The file descriptor.
     * @param buffer Destination buffer receiving the read bytes.
     * @param count Maximum number of bytes to read.
     * @return Bytes read, a negated errno on failure, or CAPIO_TO_KERNEL if the kernel runs the
     * call.
     */
    static CPResult_t read(int fd, void *buffer, off64_t count);

    /**
     * @brief Handle readv(2) at the current file offset.
     *
     * Dispatches to readvMemory() in the memory variant or readvFs() in the FS variant.
     *
     * @param fd The file descriptor.
     * @param iov Array of scatter buffers filled in order.
     * @param iovcnt Number of entries in @p iov.
     * @return Total bytes read, a negated errno on failure, or CAPIO_TO_KERNEL if the kernel runs
     * the call.
     */
    static CPResult_t readv(int fd, const struct iovec *iov, int iovcnt);

    /**
     * @brief Handle pread64(2).
     *
     * In the memory variant, throws CapioUnimplementedException for CAPIO files. In the FS
     * variant, waits for [@p offset, @p offset + @p count) when @p offset >= 0 and delegates to
     * the kernel.
     *
     * @param fd The file descriptor.
     * @param count Maximum number of bytes to read.
     * @param offset File offset at which the read starts.
     * @return CAPIO_TO_KERNEL for non-CAPIO descriptors or in the FS variant.
     * @throws CapioUnimplementedException In the memory variant when @p fd is a CAPIO file.
     */
    static CPResult_t pread(int fd, off64_t count, off64_t offset);

    /**
     * @brief Handle preadv(2) and preadv2(2).
     *
     * In the memory variant, throws CapioUnimplementedException for CAPIO files. In the FS
     * variant, waits for the combined length of @p iov starting at @p offset (or the current file
     * offset when @p offset == -1) and delegates to the kernel.
     *
     * @param fd The file descriptor.
     * @param iov Array of scatter buffers filled in order.
     * @param iovcnt Number of entries in @p iov.
     * @param offset File offset at which the read starts, or -1 (preadv2) for the current file
     * offset.
     * @return CAPIO_TO_KERNEL for non-CAPIO descriptors or in the FS variant.
     * @throws CapioUnimplementedException In the memory variant when @p fd is a CAPIO file.
     */
    static CPResult_t preadv(int fd, const struct iovec *iov, int iovcnt, off64_t offset);

    /**
     * @brief Wait in the FS variant until bytes [@p offset, @p offset + @p count) are readable.
     *
     * Because data live on the host filesystem, the client reads through the kernel and contacts
     * the server only to synchronize streaming producers and consumers. Skips non-CAPIO
     * descriptors, write-only descriptors, non-regular files, and ranges already known to be
     * available in the local cache.
     *
     * Required wait ranges by caller:
     * - `read`, `readv`, `pread`, `preadv`, `preadv2`: `offset + count`
     * - `copy_file_range`, `sendfile`, `splice`: `offset + 1` (callers loop on short transfers)
     * - `SEEK_DATA`, `SEEK_HOLE`: `offset + 1`
     * - `SEEK_END`, `FICLONE`, `FICLONERANGE`: `CAPIO_UNTIL_COMMIT_FS` (the end of a stream is
     *   unknown before commit and clones cannot stream)
     *
     * Note that `mmap` is not intercepted (CAPIO and libc use it internally), so mapping an
     * uncommitted file may miss trailing data. In `update` mode the server waits until commit;
     * `stat` and `fstat` never wait for data and report the current size in `no_update` mode.
     *
     * @param fd The descriptor being read or queried.
     * @param offset Starting byte offset, or a negative value to query the current descriptor
     * offset via Kernel::lseek().
     * @param count Number of bytes required (or CAPIO_UNTIL_COMMIT_FS to wait for commit).
     */
    static void waitForDataFs(int fd, off64_t offset, off64_t count);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_READ_HPP
