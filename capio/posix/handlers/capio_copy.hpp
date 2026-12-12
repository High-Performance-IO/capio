#ifndef CAPIO_POSIX_HANDLERS_CAPIO_COPY_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_COPY_HPP

#include <sys/types.h>

#include "utils/types.hpp"

/**
 * What CAPIO does for the system calls that copy data between two descriptors: copy_file_range,
 * splice and sendfile.
 *
 * copy_file_range copies between two files, and in the memory variant CAPIO does it. splice and
 * sendfile move data inside the kernel, so CAPIO never sees it: in the memory variant a CAPIO
 * descriptor is a descriptor of /dev/null and the data would be lost, so they fail with EINVAL, as
 * for a file that does not support them, and tools such as cp and cat then copy with read and
 * write. In the FS variant the kernel copies, into or out of a CAPIO file, once there is data to
 * copy.
 *
 * The members do not read the arguments of a system call: an entry point extracts and casts them.
 */
class CapioCopy {
  protected:
    // The steps of a copy. They are not private so that the unit tests reach them.

    /**
     * Gather what a copy needs to know about @p fd, and the position the copy starts at: the offset
     * passed by the caller, or else the descriptor offset.
     *
     * @param fd
     * @param offset the offset passed by the caller, or nullptr
     * @param tid
     * @return the end of the copy; is_open is false, and the other fields are not set, if @p fd is
     * not an open descriptor
     */
    static CPCopyFileRangeEnd_t gatherEnd(const int fd, loff_t *offset, const long tid);

    /**
     * Move the CAPIO descriptor of @p end to the position of the next read or write. The two ends
     * may share the descriptor offset, as for the same descriptor or a duplicate, so the offset is
     * set before each read and write and not only once.
     *
     * @param end
     * @param tid
     */
    static void seekEnd(const CPCopyFileRangeEnd_t &end, const long tid);

    /**
     * Read up to @p count bytes from @p end into @p buffer.
     *
     * @param end
     * @param buffer
     * @param count
     * @param tid
     * @return the number of bytes read, 0 at the end of the file, or -errno
     */
    static off64_t readEnd(CPCopyFileRangeEnd_t &end, char *buffer, const off64_t count,
                           const long tid);

    /**
     * Write up to @p count bytes of @p buffer to @p end.
     *
     * @param end
     * @param buffer
     * @param count
     * @param tid
     * @return the number of bytes written, or -errno
     */
    static off64_t writeEnd(CPCopyFileRangeEnd_t &end, const char *buffer, const off64_t count,
                            const long tid);

    /**
     * Write all the @p count bytes of @p buffer to @p end, writing the rest again after a short
     * write.
     *
     * @param end
     * @param buffer
     * @param count
     * @param error set to -errno when a write fails
     * @param tid
     * @return the number of bytes written: @p count, or fewer if a write failed
     */
    static off64_t writeAll(CPCopyFileRangeEnd_t &end, const char *buffer, const off64_t count,
                            off64_t &error, const long tid);

    /**
     * Give back to the input the @p count bytes it was read past the data copied, when a write
     * fails halfway: the next copy starts from the first byte not copied.
     *
     * @param end
     * @param count
     */
    static void unread(CPCopyFileRangeEnd_t &end, const off64_t count);

    /**
     * Set the offsets of @p end once the copy is done: the offset passed by the caller is advanced
     * by the bytes copied and the CAPIO descriptor offset goes back to where it was, or the CAPIO
     * descriptor offset moves past the bytes copied when no offset was passed.
     *
     * @param end
     * @param copied
     * @param tid
     */
    static void finishEnd(CPCopyFileRangeEnd_t &end, const off64_t copied, const long tid);

    /**
     * Copy @p count bytes between two CAPIO descriptors on the server: the server copies the data
     * from one file to the other, and the data never comes to the client. The server copies up to
     * the end of the data that follows the input position at each request, so the client asks until
     * @p count bytes are copied or the input ends.
     *
     * @param in
     * @param out
     * @param count
     * @param tid
     * @return the number of bytes copied
     */
    static off64_t onServer(CPCopyFileRangeEnd_t &in, CPCopyFileRangeEnd_t &out,
                            const off64_t count, const long tid);

    /**
     * Copy @p count bytes between a CAPIO descriptor and a descriptor of the kernel, through a
     * buffer of one CAPIO cache line: each chunk is read from @p in and written to @p out, until
     * @p count bytes are copied, the input ends, or a read or a write fails. A chunk of one line
     * fills one line of the read cache and one line of the write cache, as a read and write loop of
     * the same size would.
     *
     * @param in
     * @param out
     * @param count
     * @param error set to -errno when a read or a write fails, or the buffer cannot be mapped
     * @param tid
     * @return the number of bytes copied
     */
    static off64_t throughBuffer(CPCopyFileRangeEnd_t &in, CPCopyFileRangeEnd_t &out,
                                 const off64_t count, off64_t &error, const long tid);

    /**
     * splice and sendfile: in the memory variant they fail on a CAPIO descriptor, in the FS variant
     * the kernel runs them once there is data.
     *
     * @param fd_in the descriptor the data comes from
     * @param off_in the offset of the copy in @p fd_in, or nullptr for the file offset
     * @param count the number of bytes to copy
     * @param fd_out the descriptor the data goes to
     * @param tid the thread that made the call
     * @return -EINVAL, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t inKernelCopy(int fd_in, const loff_t *off_in, size_t count, int fd_out,
                                   long tid);

  public:
    /**
     * copy_file_range. In the memory variant CAPIO copies if either descriptor is a CAPIO one; in
     * the FS variant the kernel does, once there is data.
     *
     * @param fd_in the descriptor the data comes from
     * @param off_in the offset in @p fd_in, or nullptr for the file offset
     * @param fd_out the descriptor the data goes to
     * @param off_out the offset in @p fd_out, or nullptr for the file offset
     * @param len the number of bytes to copy
     * @param flags must be 0
     * @param tid the thread that made the call
     * @return the bytes copied, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t copyFileRange(int fd_in, loff_t *off_in, int fd_out, loff_t *off_out,
                                    size_t len, unsigned int flags, long tid);

    /**
     * splice, which moves data inside the kernel: see the class.
     *
     * @param fd_in the descriptor the data comes from
     * @param off_in the offset in @p fd_in, or nullptr for the file offset
     * @param fd_out the descriptor the data goes to
     * @param len the number of bytes to copy
     * @param tid the thread that made the call
     * @return the bytes copied, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t splice(int fd_in, const loff_t *off_in, int fd_out, size_t len, long tid);

    /**
     * sendfile, which moves data inside the kernel: see the class.
     *
     * @param out_fd the descriptor the data goes to
     * @param in_fd the descriptor the data comes from
     * @param offset the offset in @p in_fd, or nullptr for the file offset
     * @param count the number of bytes to copy
     * @param tid the thread that made the call
     * @return the bytes copied, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t sendfile(int out_fd, int in_fd, const loff_t *offset, size_t count, long tid);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_COPY_HPP
