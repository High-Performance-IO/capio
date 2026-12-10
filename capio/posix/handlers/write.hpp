#ifndef CAPIO_POSIX_HANDLERS_WRITE_HPP
#define CAPIO_POSIX_HANDLERS_WRITE_HPP

#if defined(SYS_write) || defined(SYS_writev)

#include "utils/common.hpp"
#include "utils/data.hpp"
#include "utils/requests.hpp"
#include "utils/tid.hpp"

inline CPResult_t capio_write(int fd, const void *buffer, off64_t count, long tid) {
    START_LOG(tid, "call(fd=%d, buf=0x%08x, count=%ld)", fd, buffer, count);

    if (fd_table->contains(fd)) {
        if (count > SSIZE_MAX) {
            ERR_EXIT("Capio does not support writes bigger than "
                     "SSIZE_MAX yet");
        }

        capio_cached_write(fd, buffer, count);

        return count;
    } else {
        return CAPIO_TO_KERNEL;
    }
}

inline CPResult_t capio_writev(int fd, const struct iovec *iov, int iovcnt, long tid) {
    START_LOG(tid, "call(fd=%d, iov.iov_base=0x%08x, iov.iov_len=%ld, iovcnt=%d)", fd,
              iov->iov_base, iov->iov_len, iovcnt);

    if (fd_table->contains(fd)) {
        LOG("fd %d exists and is a capio fd", fd);
        off64_t tot_bytes = 0;
        LOG("iov setup completed. starting write request loop");
        for (int i = 0; i < iovcnt; ++i) {
            if (iov[i].iov_len != 0) {
                tot_bytes += *capio_write(fd, iov[i].iov_base, iov[i].iov_len, tid);
            }
        }
        return tot_bytes;
    } else {
        LOG("fd %d is not a capio fd", fd);
        return CAPIO_TO_KERNEL;
    }
}

CPResult_t write_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    FS_MODE({ return CAPIO_TO_KERNEL; })
    auto fd         = static_cast<int>(arg0);
    const auto *buf = reinterpret_cast<const void *>(arg1);
    auto count      = static_cast<off64_t>(arg2);

    return capio_write(fd, buf, count, capio_tid());
}

CPResult_t writev_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    FS_MODE({ return CAPIO_TO_KERNEL; })
    auto fd         = static_cast<int>(arg0);
    const auto *iov = reinterpret_cast<const struct iovec *>(arg1);
    auto iovcnt     = static_cast<int>(arg2);

    return capio_writev(fd, iov, iovcnt, capio_tid());
}

#endif // SYS_write || SYS_writev
#endif // CAPIO_POSIX_HANDLERS_WRITE_HPP
