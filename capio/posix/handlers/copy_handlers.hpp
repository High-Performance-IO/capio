#ifndef CAPIO_POSIX_HANDLERS_COPY_HANDLERS_HPP
#define CAPIO_POSIX_HANDLERS_COPY_HANDLERS_HPP

#include <string_view>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

class CopyHandlers {
  public:
#if defined(SYS_copy_file_range)

    /**
     * Gather what a copy needs to know about @fd, and the position the copy starts at: the offset
     * passed by the caller, or else the descriptor offset.
     *
     * @param fd
     * @param offset the offset passed by the caller, or nullptr
     * @param tid
     * @return the end of the copy; is_open is false, and the other fields are not set, if @fd is
     * not an open descriptor
     */
    static CPCopyFileRangeEnd_t capio_copy_file_range_end(const int fd, loff_t *offset,
                                                          const long tid);

    /**
     * Move the CAPIO descriptor of @end to the position of the next read or write. The two ends may
     * share the descriptor offset, as for the same descriptor or a duplicate, so the offset is set
     * before each read and write and not only once.
     *
     * @param end
     * @param tid
     */
    static void capio_copy_file_range_seek(const CPCopyFileRangeEnd_t &end, const long tid);

    /**
     * Read up to @count bytes from @end into @buffer.
     *
     * @param end
     * @param buffer
     * @param count
     * @param tid
     * @return the number of bytes read, 0 at the end of the file, or -errno
     */
    static off64_t capio_copy_file_range_read(CPCopyFileRangeEnd_t &end, char *buffer,
                                              const off64_t count, const long tid);

    /**
     * Write up to @count bytes of @buffer to @end.
     *
     * @param end
     * @param buffer
     * @param count
     * @param tid
     * @return the number of bytes written, or -errno
     */
    static off64_t capio_copy_file_range_write(CPCopyFileRangeEnd_t &end, const char *buffer,
                                               const off64_t count, const long tid);

    /**
     * Write all the @count bytes of @buffer to @end, writing the rest again after a short write.
     *
     * @param end
     * @param buffer
     * @param count
     * @param error set to -errno when a write fails
     * @param tid
     * @return the number of bytes written: @count, or fewer if a write failed
     */
    static off64_t capio_copy_file_range_write_all(CPCopyFileRangeEnd_t &end, const char *buffer,
                                                   const off64_t count, off64_t &error,
                                                   const long tid);

    /**
     * Give back to the input the @count bytes it was read past the data copied, when a write fails
     * halfway: the next copy starts from the first byte not copied.
     *
     * @param end
     * @param count
     */
    static void capio_copy_file_range_unread(CPCopyFileRangeEnd_t &end, const off64_t count);

    /**
     * Set the offsets of @end once the copy is done: the offset passed by the caller is advanced by
     * the bytes copied and the CAPIO descriptor offset goes back to where it was, or the CAPIO
     * descriptor offset moves past the bytes copied when no offset was passed.
     *
     * @param end
     * @param copied
     * @param tid
     */
    static void capio_copy_file_range_finish(CPCopyFileRangeEnd_t &end, const off64_t copied,
                                             const long tid);

    /**
     * Copy @count bytes between two CAPIO descriptors on the server: the server copies the data
     * from one file to the other, and the data never comes to the client. The server copies up to
     * the end of the data that follows the input position at each request, so the client asks until
     * @count bytes are copied or the input ends.
     *
     * @param in
     * @param out
     * @param count
     * @param tid
     * @return the number of bytes copied
     */
    static off64_t capio_copy_file_range_on_server(CPCopyFileRangeEnd_t &in,
                                                   CPCopyFileRangeEnd_t &out, const off64_t count,
                                                   const long tid);

    /**
     * Copy @count bytes between a CAPIO descriptor and a descriptor of the kernel, through a buffer
     * of one CAPIO cache line: each chunk is read from @in and written to @out, until @count bytes
     * are copied, the input ends, or a read or a write fails. A chunk of one line fills one line of
     * the read cache and one line of the write cache, as a read and write loop of the same size
     * would.
     *
     * @param in
     * @param out
     * @param count
     * @param error set to -errno when a read or a write fails, or the buffer cannot be mapped
     * @param tid
     * @return the number of bytes copied
     */
    static off64_t capio_copy_file_range_through_buffer(CPCopyFileRangeEnd_t &in,
                                                        CPCopyFileRangeEnd_t &out,
                                                        const off64_t count, off64_t &error,
                                                        const long tid);

    static CPResult_t capio_copy_file_range(const int fd_in, loff_t *off_in, const int fd_out,
                                            loff_t *off_out, const size_t len,
                                            const unsigned int flags, const long tid);

#endif // SYS_copy_file_range

    /**
     * splice and sendfile move data inside the kernel, so CAPIO never sees it. In the memory
     * variant a CAPIO descriptor is a descriptor of /dev/null, and the data would be lost. They
     * fail with EINVAL, as for a file that does not support them, and copy tools such as cp and cat
     * then copy with read and write, which CAPIO handles. copy_file_range, which copies between two
     * files, is done by CAPIO instead: see handlers/copy_file_range.hpp.
     *
     * In the FS variant the kernel copies, into or out of a CAPIO file, once there is data to copy.
     */

#if defined(SYS_splice) || defined(SYS_sendfile)

    /// @param off_in the offset of the copy in @p fd_in, or nullptr for the file offset
    static CPResult_t capio_in_kernel_copy(int fd_in, const loff_t *off_in, size_t count,
                                           int fd_out);

#endif // SYS_splice || SYS_sendfile
};

#endif
