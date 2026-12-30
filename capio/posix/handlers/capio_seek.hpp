/**
 * @file capio_seek.hpp
 * @brief Handler declarations for file-offset positioning (lseek).
 */

#ifndef CAPIO_POSIX_HANDLERS_CAPIO_SEEK_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_SEEK_HPP

#include <sys/types.h>

#include "utils/types.hpp"

/**
 * @brief Handler for the lseek(2) system call.
 *
 * Invoked by CapioSyscallAdapter after extracting raw syscall arguments (and by CapioUring for
 * positional SQEs). In the memory variant, CAPIO maintains the descriptor offset in
 * FileDescriptorTable and synchronizes with the server via ClientRequests for SEEK_END, SEEK_DATA,
 * and SEEK_HOLE. In the FS variant, CAPIO tracks offsets for server-listed directories and waits
 * for streaming data or file commit before letting the kernel perform SEEK_END, SEEK_DATA, or
 * SEEK_HOLE.
 *
 * Returns a CPResult_t: the resulting offset, a negated errno, or CAPIO_TO_KERNEL when the kernel
 * runs the call directly.
 */
class CapioSeek {
  private:
    /**
     * @brief Compute @p base + @p offset while detecting signed 64-bit overflow.
     *
     * @param base Starting file offset.
     * @param offset Signed displacement to add to @p base.
     * @return @p base + @p offset, or -1 on signed overflow (which callers report as -EINVAL).
     */
    static off64_t seekTarget(off64_t base, off64_t offset);

    /**
     * @brief Handle lseek(2) on a CAPIO file descriptor in the memory variant.
     *
     * Flushes read-cache lines for @p fd and pending writes so the server has an up-to-date view
     * of the file, then computes and updates the descriptor offset on the client and server.
     *
     * @param fd A CAPIO file descriptor.
     * @param offset Offset relative to @p whence.
     * @param whence One of SEEK_SET, SEEK_CUR, SEEK_END, SEEK_DATA, or SEEK_HOLE.
     * @return The resulting offset on success, or a negated errno (-EINVAL for invalid @p whence,
     * negative result, or overflow; -EIO if the server disconnected during SEEK_END; -ENXIO if no
     * data or hole exists at or after @p offset).
     */
    static CPResult_t lseekMemory(int fd, off64_t offset, int whence);

    /**
     * @brief Handle lseek(2) on a CAPIO file descriptor in the FS variant.
     *
     * For server-listed directories (not marked kernel-listed), tracks SEEK_SET and SEEK_CUR
     * offsets directly in FileDescriptorTable (supporting seekdir, rewinddir, and telldir). For
     * regular files, waits for commit on SEEK_END and returns CAPIO_TO_KERNEL, or waits for data
     * at @p offset on SEEK_DATA/SEEK_HOLE and retries after waiting for commit if Kernel::lseek()
     * initially returns -ENXIO.
     *
     * @param fd A CAPIO file descriptor.
     * @param offset Offset relative to @p whence.
     * @param whence One of SEEK_SET, SEEK_CUR, SEEK_END, SEEK_DATA, or SEEK_HOLE.
     * @return The resulting offset, a negated errno (e.g., -EINVAL, -ENXIO), or CAPIO_TO_KERNEL
     * when the kernel executes the seek.
     */
    static CPResult_t lseekFs(int fd, off64_t offset, int whence);

  public:
    /**
     * @brief Handle lseek(2), returning CAPIO_TO_KERNEL if @p fd is not a CAPIO file.
     *
     * Dispatches to lseekMemory() in the memory variant or lseekFs() in the FS variant.
     *
     * @param fd The file descriptor.
     * @param offset Offset relative to @p whence.
     * @param whence One of SEEK_SET, SEEK_CUR, SEEK_END, SEEK_DATA, or SEEK_HOLE.
     * @return The resulting file offset, a negated errno on failure, or CAPIO_TO_KERNEL if the
     * kernel runs the call.
     */
    static CPResult_t lseek(int fd, off64_t offset, int whence);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_SEEK_HPP
