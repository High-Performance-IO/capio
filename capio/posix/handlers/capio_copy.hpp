/**
 * @file capio_copy.hpp
 * @brief Handler declarations for file-copying system calls (copy_file_range, splice, sendfile).
 */

#ifndef CAPIO_POSIX_HANDLERS_CAPIO_COPY_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_COPY_HPP

#include <sys/types.h>

#include "utils/types.hpp"

/**
 * @brief Handler for system calls that copy data between descriptors: copy_file_range, splice,
 * and sendfile.
 *
 * Invoked by CapioSyscallAdapter after extracting raw syscall arguments. In the memory variant,
 * copy_file_range is executed by CAPIO (server-side when both descriptors are CAPIO files, or
 * through a mapped bounce buffer when one descriptor belongs to the kernel); splice and sendfile
 * cannot see CAPIO data because descriptors back /dev/null, so they return -EINVAL on CAPIO files
 * to let tools such as cp and cat fall back to read and write. In the FS variant, CAPIO waits for
 * input data to become available via CapioRead::waitForDataFs() and returns CAPIO_TO_KERNEL so the
 * kernel performs the copy directly.
 *
 * Each public member returns a CPResult_t: bytes copied, a negated errno, or CAPIO_TO_KERNEL.
 */
class CapioCopy {
  protected:
    // Helper steps of a memory-variant copy, kept protected so unit tests can exercise them.

    /**
     * @brief Compute the maximum number of bytes transferred in a single copy call.
     *
     * Matches the kernel's unexported MAX_RW_COUNT limit (INT_MAX rounded down to a page boundary),
     * computed from the system page size read via getauxval(AT_PAGESZ) without issuing a syscall.
     *
     * @return The maximum byte count copied by a single call.
     */
    static off64_t maxRwCount();

    /**
     * @brief Inspect one endpoint of a copy_file_range call and determine its starting offset.
     *
     * For a CAPIO descriptor, flushes the write cache before querying ClientRequests::fstat() so
     * the reported file size includes buffered writes, and records the descriptor's current offset.
     * For a kernel descriptor, queries Kernel::fcntl(), Kernel::fstat(), and Kernel::lseek().
     *
     * @param fd The source or destination file descriptor.
     * @param offset Optional caller-supplied offset pointer, or nullptr to use the descriptor
     * offset.
     * @return A populated CPCopyFileRangeEnd_t; its is_open field is false if @p fd is not an open
     * descriptor.
     */
    static CPCopyFileRangeEnd_t gatherEnd(const int fd, loff_t *offset);

    /**
     * @brief Synchronize a CAPIO descriptor's offset to @p end.position if they differ.
     *
     * Because source and destination descriptors may share an open file description, the offset is
     * positioned before each read and write rather than once at the start of the copy.
     *
     * @param end The CAPIO endpoint whose descriptor offset should be updated.
     */
    static void seekEnd(const CPCopyFileRangeEnd_t &end);

    /**
     * @brief Read up to @p count bytes from @p end into @p buffer.
     *
     * Reads through the CAPIO cache for a CAPIO endpoint, Kernel::pread() when an explicit offset
     * was supplied for a kernel endpoint, or Kernel::read() otherwise. Advances @p end.position
     * when applicable.
     *
     * @param end The input endpoint being read from.
     * @param buffer Destination buffer receiving the read bytes.
     * @param count Maximum number of bytes to read.
     * @return The number of bytes read, 0 at end-of-file, or a negated errno on failure.
     */
    static off64_t readEnd(CPCopyFileRangeEnd_t &end, char *buffer, const off64_t count);

    /**
     * @brief Write up to @p count bytes from @p buffer to @p end.
     *
     * Writes through the CAPIO cache for a CAPIO endpoint, Kernel::pwrite() when an explicit
     * offset was supplied for a kernel endpoint, or Kernel::write() otherwise. Advances
     * @p end.position when applicable.
     *
     * @param end The output endpoint being written to.
     * @param buffer Source buffer containing the bytes to write.
     * @param count Number of bytes to write.
     * @return The number of bytes written, or a negated errno on failure.
     */
    static off64_t writeEnd(CPCopyFileRangeEnd_t &end, const char *buffer, const off64_t count);

    /**
     * @brief Write all @p count bytes of @p buffer to @p end, retrying after short writes.
     *
     * Stops if writeEnd() returns a non-positive value; a zero-byte write is reported as -EIO.
     *
     * @param end The output endpoint being written to.
     * @param buffer Source buffer containing the bytes to write.
     * @param count Total number of bytes to write.
     * @param error Output parameter set to a negated errno if a write fails.
     * @return The total number of bytes written (@p count on success, or fewer on failure).
     */
    static off64_t writeAll(CPCopyFileRangeEnd_t &end, const char *buffer, const off64_t count,
                            off64_t &error);

    /**
     * @brief Rewind the input endpoint by @p count bytes that were read but not written.
     *
     * Used after a partial or failed write so the input position stays at the first uncopied byte.
     * Adjusts @p end.position for CAPIO or explicit-offset endpoints, or seeks backward with
     * Kernel::lseek() for implicit-offset kernel descriptors.
     *
     * @param end The input endpoint to rewind.
     * @param count Number of unread bytes to give back.
     */
    static void unread(CPCopyFileRangeEnd_t &end, const off64_t count);

    /**
     * @brief Finalize caller and descriptor offsets for @p end after a copy completes.
     *
     * When an explicit caller offset was provided, advances it by @p copied and restores the
     * saved descriptor offset for CAPIO endpoints. Otherwise updates the CAPIO descriptor offset
     * to the final copy position.
     *
     * @param end The endpoint whose offsets should be finalized.
     * @param copied Total number of bytes actually copied.
     */
    static void finishEnd(CPCopyFileRangeEnd_t &end, const off64_t copied);

    /**
     * @brief Copy up to @p count bytes directly on the server between two CAPIO descriptors.
     *
     * Flushes the thread's write and read caches, then loops on ClientRequests::copyFileRange()
     * until @p count bytes have been copied, end-of-file is reached, or the server connection is
     * lost.
     *
     * @param in The CAPIO input endpoint.
     * @param out The CAPIO output endpoint.
     * @param count Maximum number of bytes to copy.
     * @param error Output parameter set to -EIO if the server storing @p in disconnects.
     * @return The total number of bytes copied.
     */
    static off64_t onServer(CPCopyFileRangeEnd_t &in, CPCopyFileRangeEnd_t &out,
                            const off64_t count, off64_t &error);

    /**
     * @brief Copy up to @p count bytes between a CAPIO descriptor and a kernel descriptor.
     *
     * Allocates a bounce buffer of up to one CAPIO cache line via Kernel::mmap() (avoiding
     * malloc-triggered intercepted syscalls), transfers chunks with readEnd() and writeAll(),
     * rewinds unread bytes on short/failed writes, and unmaps the buffer via Kernel::munmap().
     *
     * @param in The input endpoint.
     * @param out The output endpoint.
     * @param count Maximum number of bytes to copy.
     * @param error Output parameter set to a negated errno if mapping, reading, or writing fails.
     * @return The total number of bytes copied.
     */
    static off64_t throughBuffer(CPCopyFileRangeEnd_t &in, CPCopyFileRangeEnd_t &out,
                                 const off64_t count, off64_t &error);

    /**
     * @brief Shared implementation for in-kernel copy syscalls (splice and sendfile).
     *
     * In the memory variant, returns -EINVAL when either descriptor is a CAPIO file and
     * CAPIO_TO_KERNEL otherwise. In the FS variant, waits for at least 1 byte of input data when
     * @p count is non-zero via CapioRead::waitForDataFs() and returns CAPIO_TO_KERNEL.
     *
     * @param fd_in The source descriptor.
     * @param off_in Optional input offset pointer, or nullptr for the descriptor offset.
     * @param count The number of bytes requested to copy.
     * @param fd_out The destination descriptor.
     * @return -EINVAL for a CAPIO file in the memory variant, or CAPIO_TO_KERNEL otherwise.
     */
    static CPResult_t inKernelCopy(int fd_in, const loff_t *off_in, size_t count, int fd_out);

  public:
    /**
     * @brief Handle copy_file_range(2).
     *
     * In the FS variant, waits for at least 1 byte of input data when @p len is non-zero and
     * delegates the copy to the kernel. In the memory variant, handles the copy if either
     * descriptor is a CAPIO file: validates flags, descriptor modes, file types, offset overflow,
     * negative offsets, and self-overlap, then copies up to maxRwCount() bytes via onServer() or
     * throughBuffer() and updates offsets via finishEnd().
     *
     * @param fd_in The source file descriptor.
     * @param off_in Optional pointer to the source offset (updated on completion), or nullptr to
     * use and advance the descriptor offset.
     * @param fd_out The destination file descriptor.
     * @param off_out Optional pointer to the destination offset (updated on completion), or
     * nullptr to use and advance the descriptor offset.
     * @param len Maximum number of bytes to copy.
     * @param flags Copy flags; must be 0.
     * @return The number of bytes copied, a negated errno (if no bytes were copied or validation
     * failed), or CAPIO_TO_KERNEL if the kernel runs the call.
     */
    static CPResult_t copyFileRange(int fd_in, loff_t *off_in, int fd_out, loff_t *off_out,
                                    size_t len, unsigned int flags);

    /**
     * @brief Handle splice(2).
     *
     * Delegates to inKernelCopy(): returns -EINVAL for CAPIO files in the memory variant, or waits
     * for input data and returns CAPIO_TO_KERNEL in the FS variant.
     *
     * @param fd_in The source file descriptor.
     * @param off_in Optional pointer to the source offset, or nullptr for the descriptor offset.
     * @param fd_out The destination file descriptor.
     * @param len Maximum number of bytes to copy.
     * @return -EINVAL for a CAPIO file in the memory variant, or CAPIO_TO_KERNEL if the kernel
     * runs the call.
     */
    static CPResult_t splice(int fd_in, const loff_t *off_in, int fd_out, size_t len);

    /**
     * @brief Handle sendfile(2).
     *
     * Delegates to inKernelCopy(): returns -EINVAL for CAPIO files in the memory variant, or waits
     * for input data and returns CAPIO_TO_KERNEL in the FS variant.
     *
     * @param out_fd The destination file descriptor.
     * @param in_fd The source file descriptor.
     * @param offset Optional pointer to the source offset, or nullptr for the descriptor offset.
     * @param count Maximum number of bytes to copy.
     * @return -EINVAL for a CAPIO file in the memory variant, or CAPIO_TO_KERNEL if the kernel
     * runs the call.
     */
    static CPResult_t sendfile(int out_fd, int in_fd, const loff_t *offset, size_t count);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_COPY_HPP
