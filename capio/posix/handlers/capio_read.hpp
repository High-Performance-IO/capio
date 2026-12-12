#ifndef CAPIO_POSIX_HANDLERS_CAPIO_READ_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_READ_HPP

#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

/**
 * What CAPIO does for the system calls that read: read, readv, pread, preadv and preadv2.
 *
 * In the memory variant CAPIO gives the data of its files. In the FS variant the data are on the
 * file system: CAPIO only waits until they can be read, then the kernel runs the call.
 *
 * The members do not read the arguments of a system call: an entry point extracts and casts them.
 */
class CapioRead {
  private:
    /**
     * read in the memory variant: from the read cache, at the file offset.
     *
     * @param fd the descriptor
     * @param buffer where the bytes go
     * @param count how many bytes to read
     * @param tid the thread that made the call
     * @return the bytes read, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t readMemory(int fd, void *buffer, off64_t count, long tid);

    /**
     * readv in the memory variant.
     *
     * @param fd the descriptor
     * @param iov the buffers, in the order they are filled
     * @param iovcnt how many buffers there are
     * @param tid the thread that made the call
     * @return the bytes read, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t readvMemory(int fd, const struct iovec *iov, int iovcnt, long tid);

    /**
     * read in the FS variant: wait for the data, then the kernel reads.
     *
     * @param fd the descriptor
     * @param buffer where the bytes go
     * @param count how many bytes to read
     * @param tid the thread that made the call
     * @return CAPIO_TO_KERNEL
     */
    static CPResult_t readFs(int fd, void *buffer, off64_t count, long tid);

    /**
     * readv in the FS variant: wait for the data of all the buffers.
     *
     * @param fd the descriptor
     * @param iov the buffers, in the order they are filled
     * @param iovcnt how many buffers there are
     * @param tid the thread that made the call
     * @return CAPIO_TO_KERNEL
     */
    static CPResult_t readvFs(int fd, const struct iovec *iov, int iovcnt, long tid);

    /**
     * The bytes of the buffers of a vectored call.
     *
     * @param iov the buffers, in the order they are filled
     * @param iovcnt how many buffers there are
     * @return the sum of their lengths, LLONG_MAX if it is more
     */
    static off64_t iovLength(const struct iovec *iov, int iovcnt);

  public:
    /**
     * read, at the file offset.
     *
     * @param fd the descriptor
     * @param buffer where the bytes go
     * @param count how many bytes to read
     * @param tid the thread that made the call
     * @return the bytes read, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t read(int fd, void *buffer, off64_t count, long tid);

    /**
     * readv, at the file offset.
     *
     * @param fd the descriptor
     * @param iov the buffers, in the order they are filled
     * @param iovcnt how many buffers there are
     * @param tid the thread that made the call
     * @return the bytes read, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t readv(int fd, const struct iovec *iov, int iovcnt, long tid);

    /**
     * pread. The memory variant does not implement it on CAPIO files.
     *
     * @param fd the descriptor
     * @param count how many bytes to read
     * @param offset where the read starts
     * @param tid the thread that made the call
     * @return CAPIO_TO_KERNEL; the memory variant throws CapioUnimplementedException for a
     * CAPIO descriptor
     */
    static CPResult_t pread(int fd, off64_t count, off64_t offset, long tid);

    /**
     * preadv and preadv2. The memory variant does not implement them on CAPIO files.
     *
     * @param fd the descriptor
     * @param iov the buffers, in the order they are filled
     * @param iovcnt how many buffers there are
     * @param offset where the read starts, -1 for the file offset
     * @param tid the thread that made the call
     * @return CAPIO_TO_KERNEL; the memory variant throws CapioUnimplementedException for a
     * CAPIO descriptor
     */
    static CPResult_t preadv(int fd, const struct iovec *iov, int iovcnt, off64_t offset, long tid);

    /**
     * FS variant: block until the bytes from @p offset (the file offset if negative) to @p offset +
     * @p count can be read. Then the kernel runs the call that hands them out.
     *
     * The data are on the file system, so the posix component reads them itself, through the
     * kernel: only the wait goes through the server. That is faster, and keeps the server out of
     * the path of the data. Every such call waits for what it needs:
     *
     *   read, readv, pread, preadv, preadv2   offset + count
     *   copy_file_range, sendfile, splice     offset + 1: their callers loop on short results
     *   SEEK_DATA, SEEK_HOLE                  offset + 1
     *   SEEK_END, FICLONE                     the commit (CAPIO_UNTIL_COMMIT_FS): the end of a
     * stream is not known before, and clones cannot stream
     *
     * mmap does not wait: CAPIO and libc map memory with it themselves, so it is not intercepted. A
     * mapping of a file not committed yet may miss its end.
     *
     * In update mode it is the commit anyway. stat and fstat never wait for data: in no_update they
     * return the current size.
     *
     * @param fd the descriptor the call reads from
     * @param offset where the read starts, the file offset if negative
     * @param count how many bytes are needed
     * @param tid the thread that made the call
     */
    static void waitForDataFs(int fd, off64_t offset, off64_t count, long tid);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_READ_HPP
