#ifndef CAPIO_POSIX_HANDLERS_SPLICE_HPP
#define CAPIO_POSIX_HANDLERS_SPLICE_HPP

#if defined(SYS_splice) || defined(SYS_sendfile)

#include "handlers/capio_copy.hpp"
#include "utils/tid.hpp"

#ifdef SYS_splice
inline CPResult_t splice_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    // splice(fd_in, off_in, fd_out, off_out, len, flags)
    return CapioCopy::splice(static_cast<int>(arg0), reinterpret_cast<const loff_t *>(arg1),
                             static_cast<int>(arg2), static_cast<size_t>(arg4), capio_tid());
}
#endif

#ifdef SYS_sendfile
inline CPResult_t sendfile_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5) {
    // sendfile(out_fd, in_fd, offset, count)
    return CapioCopy::sendfile(static_cast<int>(arg0), static_cast<int>(arg1),
                               reinterpret_cast<const loff_t *>(arg2), static_cast<size_t>(arg3),
                               capio_tid());
}
#endif

#endif // SYS_splice || SYS_sendfile
#endif // CAPIO_POSIX_HANDLERS_SPLICE_HPP
