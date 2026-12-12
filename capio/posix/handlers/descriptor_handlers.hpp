#ifndef CAPIO_POSIX_HANDLERS_DESCRIPTOR_HANDLERS_HPP
#define CAPIO_POSIX_HANDLERS_DESCRIPTOR_HANDLERS_HPP

#include <string_view>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

#include <string>

/**
 * The file status flags F_SETFL may change. The access mode and the creation flags stay as open()
 * set them, as in the kernel.
 */
constexpr int CAPIO_FCNTL_SETFL_MASK = O_APPEND | O_ASYNC | O_DIRECT | O_NOATIME | O_NONBLOCK;

class DescriptorHandlers {
  public:
#if defined(SYS_dup) || defined(SYS_dup2) || defined(SYS_dup3)

    /**
     * dup2 and dup3: make @p fd2 a copy of @p fd. If @p fd2 is open, the kernel closes it first,
     * without a close(2) that CAPIO sees, and drops the error of that close. So a CAPIO descriptor
     * there is flushed first, as close does, and its close is told to the server once the call
     * worked.
     */
    static CPResult_t capio_dup_onto(const long tid, const int fd, const int fd2, const int flags,
                                     const bool is_dup3);

#endif // SYS_dup || SYS_dup2 || SYS_dup3

#if defined(SYS_fcntl)

    /**
     * Read/write hints set with F_SET_RW_HINT. The kernel keeps them on the inode, so they are kept
     * per CAPIO path and every descriptor of the file sees them.
     */
    static std::unordered_map<std::string, uint64_t> &capio_rw_hints();

    /**
     * Duplicate a CAPIO descriptor onto the lowest free descriptor not below @min_fd. A CAPIO
     * descriptor is a real descriptor (of /dev/null in the memory variant), so the kernel picks the
     * number.
     */
    static long capio_fcntl_dupfd(long tid, int fd, int min_fd, bool is_cloexec);

    /**
     * Advisory locks. CAPIO files have no kernel inode the processes share, so locks are not
     * enforced between processes: a lock is always granted and F_GETLK always reports the range as
     * unlocked. The arguments are checked as the kernel checks them.
     */
    static long capio_fcntl_lock(int fd, int cmd, struct flock *lock);

#endif // SYS_fcntl

#if defined(SYS_close)
#if defined(SYS_close)
    static CPResult_t capio_close(const int fd);
#endif
#endif

#if defined(SYS_close_range)
#if defined(SYS_close_range)
    static CPResult_t capio_close_range(const unsigned first, const unsigned last,
                                        const unsigned flags);
#endif
#endif

#if defined(SYS_dup) || defined(SYS_dup2) || defined(SYS_dup3)
#if defined(SYS_dup) || defined(SYS_dup2) || defined(SYS_dup3)
    static CPResult_t capio_dup(const int fd);
#endif
#endif

#if defined(SYS_fcntl)
#if defined(SYS_fcntl)
    static CPResult_t capio_fcntl(const int fd, const int cmd, const long arg);
#endif
#endif
};

#endif
