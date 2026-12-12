#ifndef CAPIO_POSIX_HANDLERS_READ_HANDLERS_HPP
#define CAPIO_POSIX_HANDLERS_READ_HANDLERS_HPP

#include <string_view>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

class ReadHandlers {
  public:
#if defined(SYS_read) || defined(SYS_readv)

    static CPResult_t capio_read(int fd, void *buffer, off64_t count, long tid);

    static CPResult_t capio_readv(int fd, const struct iovec *iov, int iovcnt, long tid);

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
     */
    static void capio_wait_for_data_fs(int fd, off64_t offset, off64_t count, long tid);

    static CPResult_t capio_read_fs(int fd, void *buffer, off64_t count, long tid);

    /// @brief The bytes of @p iovcnt buffers, LLONG_MAX if more
    static off64_t capio_iov_length(const struct iovec *iov, int iovcnt);

    static CPResult_t capio_readv_fs(int fd, const struct iovec *iov, int iovcnt, long tid);

#endif // SYS_read || SYS_readv

#if defined(SYS_pread64)
    static CPResult_t capio_pread(const int fd, [[maybe_unused]] const off64_t count,
                                  [[maybe_unused]] const off64_t offset);
#endif

#if defined(SYS_preadv) || defined(SYS_preadv2)
    static CPResult_t capio_preadv(const int fd, [[maybe_unused]] const struct iovec *iov,
                                   [[maybe_unused]] const int iovcnt,
                                   [[maybe_unused]] const off64_t offset);
#endif
};

#endif
