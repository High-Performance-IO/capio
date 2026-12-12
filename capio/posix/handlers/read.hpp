#ifndef CAPIO_POSIX_HANDLERS_READ_HPP
#define CAPIO_POSIX_HANDLERS_READ_HPP

#if defined(SYS_read) || defined(SYS_readv)

#include "handlers/capio_read.hpp"
#include "utils/tid.hpp"

inline CPResult_t read_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioRead::read(static_cast<int>(arg0), reinterpret_cast<void *>(arg1),
                           static_cast<off64_t>(arg2), capio_tid());
}

inline CPResult_t readv_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    return CapioRead::readv(static_cast<int>(arg0), reinterpret_cast<const struct iovec *>(arg1),
                            static_cast<int>(arg2), capio_tid());
}

#ifdef SYS_pread64
inline CPResult_t pread_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    // pread(fd, buffer, count, offset)
    return CapioRead::pread(static_cast<int>(arg0), static_cast<off64_t>(arg2),
                            static_cast<off64_t>(arg3), capio_tid());
}
#endif

#if defined(SYS_preadv) || defined(SYS_preadv2)
inline CPResult_t preadv_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    // preadv(fd, iov, iovcnt, offset), and preadv2, which takes -1 for the file offset
    return CapioRead::preadv(static_cast<int>(arg0), reinterpret_cast<const struct iovec *>(arg1),
                             static_cast<int>(arg2), static_cast<off64_t>(arg3), capio_tid());
}
#endif

#endif // SYS_read || SYS_readv
#endif // CAPIO_POSIX_HANDLERS_READ_HPP
