#ifndef CAPIO_POSIX_HANDLERS_CAPIO_SEEK_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_SEEK_HPP

#include <sys/types.h>

#include "utils/types.hpp"

/**
 * What CAPIO does for the system call that moves a file offset: lseek.
 *
 * In the memory variant CAPIO keeps the offset and answers from what the server knows of the file.
 * In the FS variant the kernel moves the offset, once the data the call looks for can be there.
 *
 * The members do not read the arguments of a system call: an entry point extracts and casts them.
 */
class CapioSeek {
  private:
    /**
     * The offset a relative seek goes to.
     *
     * @param base where the seek starts from
     * @param offset how far it moves
     * @return @p base + @p offset, or -1 if it overflows: Linux fails such a seek with EINVAL, as
     * one before the start of the file
     */
    static off64_t seekTarget(off64_t base, off64_t offset);

    /**
     * lseek on a CAPIO descriptor in the memory variant. The caches give the server what it does
     * not know yet, then the offset is moved on the client and on the server.
     *
     * @param fd a CAPIO descriptor
     * @param offset the offset, relative to what @p whence says
     * @param whence SEEK_SET, SEEK_CUR, SEEK_END, SEEK_DATA or SEEK_HOLE
     * @param tid the thread that made the call
     * @return the new offset, or a negated errno: EINVAL for a @p whence or an offset that is not
     * valid, ENXIO if there is no data or hole at @p offset or after it
     */
    static CPResult_t lseekMemory(int fd, off64_t offset, int whence, long tid);

    /**
     * lseek on a CAPIO descriptor in the FS variant. A seek that depends on the data or on the end
     * of the file waits for them first. A directory that the server lists gets the offset kept by
     * CAPIO.
     *
     * @param fd a CAPIO descriptor
     * @param offset the offset, relative to what @p whence says
     * @param whence SEEK_SET, SEEK_CUR, SEEK_END, SEEK_DATA or SEEK_HOLE
     * @param tid the thread that made the call
     * @return the new offset, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t lseekFs(int fd, off64_t offset, int whence, long tid);

  public:
    /**
     * lseek.
     *
     * @param fd the descriptor
     * @param offset the offset, relative to what @p whence says
     * @param whence SEEK_SET, SEEK_CUR, SEEK_END, SEEK_DATA or SEEK_HOLE
     * @param tid the thread that made the call
     * @return the new offset, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t lseek(int fd, off64_t offset, int whence, long tid);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_SEEK_HPP
