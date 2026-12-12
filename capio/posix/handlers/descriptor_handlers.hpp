#ifndef CAPIO_POSIX_HANDLERS_DESCRIPTOR_HANDLERS_HPP
#define CAPIO_POSIX_HANDLERS_DESCRIPTOR_HANDLERS_HPP

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

/**
 * What CAPIO does for the system calls that act on a descriptor itself: close, close_range, the
 * dup family and fcntl. Each member returns CAPIO_TO_KERNEL for a descriptor that is not a CAPIO
 * one, so that the kernel runs the call; otherwise it returns what the call returns, or the
 * negated errno.
 *
 * The members do not read the arguments of a system call: an entry point extracts and casts them.
 */
class DescriptorHandlers {
  public:
    /**
     * dup2 and dup3: make @p fd2 a copy of @p fd. If @p fd2 is open, the kernel closes it first,
     * without a close(2) that CAPIO sees, and drops the error of that close. So a CAPIO descriptor
     * there is flushed first, as close does, and its close is told to the server once the call
     * worked.
     *
     * @param tid the thread that made the call
     * @param fd the descriptor to copy
     * @param fd2 the number of the copy
     * @param flags the flags of dup3 (O_CLOEXEC), 0 for dup2
     * @param is_dup3 whether the call is dup3, and not dup2
     * @return @p fd2 if it worked, a negated errno if not, CAPIO_TO_KERNEL if neither descriptor is
     * a CAPIO one, or if the two are the same
     */
    static CPResult_t capio_dup_onto(const long tid, const int fd, const int fd2, const int flags,
                                     const bool is_dup3);

    /**
     * Read/write hints set with F_SET_RW_HINT. The kernel keeps them on the inode, so they are kept
     * per CAPIO path and every descriptor of the file sees them.
     *
     * @return the hints of this process, by path
     */
    static std::unordered_map<std::string, uint64_t> &capio_rw_hints();

    /**
     * Duplicate a CAPIO descriptor onto the lowest free descriptor not below @p min_fd. A CAPIO
     * descriptor is a real descriptor (of /dev/null in the memory variant), so the kernel picks the
     * number.
     *
     * @param tid the thread that made the call
     * @param fd the descriptor to copy
     * @param min_fd the lowest number the copy may have
     * @param is_cloexec whether the copy is close-on-exec (F_DUPFD_CLOEXEC)
     * @return the number of the copy, or a negated errno
     */
    static long capio_fcntl_dupfd(long tid, int fd, int min_fd, bool is_cloexec);

    /**
     * Advisory locks. CAPIO files have no kernel inode the processes share, so locks are not
     * enforced between processes: a lock is always granted and F_GETLK always reports the range as
     * unlocked. The arguments are checked as the kernel checks them.
     *
     * @param fd the CAPIO descriptor
     * @param cmd F_GETLK, F_SETLK, F_SETLKW, or their F_OFD_ versions
     * @param lock the lock to test or to set; F_GETLK sets its type to F_UNLCK
     * @return 0, or a negated errno: EFAULT for no lock, EINVAL for a type or a pid the command
     * does not take, EBADF for a lock the access mode of the descriptor does not allow
     */
    static long capio_fcntl_lock(int fd, int cmd, struct flock *lock);

    /**
     * close of a CAPIO descriptor. The kernel closes it, then the server is told, so that the
     * number may be reused by another thread only after that. The write cache is flushed first, and
     * the read cache drops the lines of the descriptor.
     *
     * @param fd the descriptor
     * @return the result of the close, or CAPIO_TO_KERNEL if @p fd is not a CAPIO descriptor
     */
    static CPResult_t capio_close(const int fd);

    /**
     * close_range on CAPIO descriptors. Only the FS variant handles them: it flushes them to get
     * the errors the kernel drops, closes them, and tells the server. The memory variant throws
     * CapioUnimplementedException if the range holds a CAPIO descriptor.
     *
     * @param first the first descriptor of the range
     * @param last the last descriptor of the range
     * @param flags CLOSE_RANGE_CLOEXEC marks the descriptors close-on-exec instead of closing them
     * @return the result of the call, or CAPIO_TO_KERNEL if the range holds no CAPIO descriptor
     */
    static CPResult_t capio_close_range(const unsigned first, const unsigned last,
                                        const unsigned flags);

    /**
     * dup of a CAPIO descriptor: the copy is a descriptor of /dev/null in the memory variant, and
     * of the kernel's dup in the FS one. It shares the offset of @p fd, and the server is told.
     *
     * @param fd the descriptor to copy
     * @return the number of the copy, a negated errno, or CAPIO_TO_KERNEL if @p fd is not a CAPIO
     * descriptor
     */
    static CPResult_t capio_dup(const int fd);

    /**
     * fcntl on a CAPIO descriptor. The duplicating commands and F_SETFD go to the kernel too,
     * and CAPIO keeps track of the copy and of close-on-exec. The others, such as the status
     * flags, the locks, the leases and the hints, are answered by CAPIO from what it keeps, as a
     * kernel does for a regular file. In the FS variant the others go to the kernel.
     *
     * @param fd the descriptor
     * @param cmd the command (F_GETFL, F_SETFD, ...)
     * @param arg the argument of the command: a number or a pointer, as the command takes it
     * @return what the command returns, a negated errno, or CAPIO_TO_KERNEL if @p fd is not a CAPIO
     * descriptor
     */
    static CPResult_t capio_fcntl(const int fd, const int cmd, const long arg);

  private:
    /**
     * The file status flags F_SETFL may change. The access mode and the creation flags stay as
     * open() set them, as in the kernel.
     */
    static constexpr int SETFL_MASK = O_APPEND | O_ASYNC | O_DIRECT | O_NOATIME | O_NONBLOCK;
};

#endif // CAPIO_POSIX_HANDLERS_DESCRIPTOR_HANDLERS_HPP
