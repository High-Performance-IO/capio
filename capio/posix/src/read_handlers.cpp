#include "handlers/read_handlers.hpp"

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/data.hpp"
#include "utils/filesystem.hpp"
#include "utils/requests.hpp"
#include "utils/tid.hpp"
#include "utils/umask.hpp"

#include "common/constants.hpp"

#if defined(SYS_read) || defined(SYS_readv)
CPResult_t ReadHandlers::capio_read(int fd, void *buffer, off64_t count, long tid) {
    START_LOG(tid, "call(fd=%d, buf=0x%08x, count=%ld)", fd, buffer, count);

    if (fd_table->contains(fd)) {
        return capio_cached_read(fd, buffer, count);
    } else {
        return CAPIO_TO_KERNEL;
    }
}
#endif

#if defined(SYS_read) || defined(SYS_readv)
CPResult_t ReadHandlers::capio_readv(int fd, const struct iovec *iov, int iovcnt, long tid) {
    START_LOG(tid, "call(fd=%d, iov.iov_base=0x%08x, iov.iov_len=%ld, iovcnt=%d)", fd,
              iov->iov_base, iov->iov_len, iovcnt);

    if (fd_table->contains(fd)) {
        LOG("fd %d exists and is a capio fd", fd);
        ssize_t tot_bytes = 0;
        LOG("iov setup completed. starting read request loop");
        for (int i = 0; i < iovcnt; ++i) {
            if (iov[i].iov_len != 0) {
                tot_bytes += capio_cached_read(fd, iov[i].iov_base, iov[i].iov_len);
            }
        }
        return tot_bytes;
    } else {
        LOG("fd %d is not a capio fd", fd);
        return CAPIO_TO_KERNEL;
    }
}
#endif

#if defined(SYS_read) || defined(SYS_readv)
void ReadHandlers::capio_wait_for_data_fs(int fd, off64_t offset, off64_t count, long tid) {
    START_LOG(tid, "call(fd=%d, offset=%ld, count=%ld)", fd, offset, count);

    struct stat info{};
    if (!fd_table->contains(fd) || (fd_table->flags(fd) & O_ACCMODE) == O_WRONLY ||
        syscall_no_intercept(SYS_fstat, fd, &info) != 0 || !S_ISREG(info.st_mode)) {
        // not CAPIO, a writer (fopen(..., "a") seeks to the end), or nothing that streams
        return;
    }
    if (offset < 0) {
        offset = std::max<long>(syscall_no_intercept(SYS_lseek, fd, 0, SEEK_CUR), 0);
    }
    read_request_cache->read(fd, count > LLONG_MAX - offset ? LLONG_MAX : offset + count, tid);
}
#endif

#if defined(SYS_read) || defined(SYS_readv)
CPResult_t ReadHandlers::capio_read_fs(int fd, void *buffer, off64_t count, long tid) {
    START_LOG(tid, "call(fd=%d, buf=0x%08x, count=%ld)", fd, buffer, count);
    ReadHandlers::capio_wait_for_data_fs(fd, -1, count, tid);
    return CAPIO_TO_KERNEL;
}
#endif

#if defined(SYS_read) || defined(SYS_readv)
off64_t ReadHandlers::capio_iov_length(const struct iovec *iov, int iovcnt) {
    off64_t count = 0;
    for (int i = 0; i < iovcnt; ++i) {
        const auto length = static_cast<off64_t>(iov[i].iov_len);
        count             = length > LLONG_MAX - count ? LLONG_MAX : count + length;
    }
    return count;
}
#endif

#if defined(SYS_read) || defined(SYS_readv)
CPResult_t ReadHandlers::capio_readv_fs(int fd, const struct iovec *iov, int iovcnt, long tid) {
    START_LOG(tid, "call(fd=%d, iovcnt=%d)", fd, iovcnt);
    return ReadHandlers::capio_read_fs(fd, nullptr, ReadHandlers::capio_iov_length(iov, iovcnt),
                                       tid);
}
#endif

#if defined(SYS_pread64)
CPResult_t ReadHandlers::capio_pread(const int fd, [[maybe_unused]] const off64_t count,
                                     [[maybe_unused]] const off64_t offset) {
    START_LOG(capio_tid(), "call(fd=%d, count=%ld, offset=%ld)", fd, count, offset);

    MEMORY_MODE({
        if (fd_table->contains(fd)) {
            throw CapioUnimplementedException("pread");
        }
        return CAPIO_TO_KERNEL;
    })
    FS_MODE({
        // A negative offset is EINVAL, from the kernel
        if (offset >= 0) {
            ReadHandlers::capio_wait_for_data_fs(fd, offset, count, capio_tid());
        }
        return CAPIO_TO_KERNEL;
    })
}
#endif

#if defined(SYS_preadv) || defined(SYS_preadv2)
CPResult_t ReadHandlers::capio_preadv(const int fd, [[maybe_unused]] const struct iovec *iov,
                                      [[maybe_unused]] const int iovcnt,
                                      [[maybe_unused]] const off64_t offset) {
    START_LOG(capio_tid(), "call(fd=%d, iovcnt=%d, offset=%ld)", fd, iovcnt, offset);

    MEMORY_MODE({
        if (fd_table->contains(fd)) {
            throw CapioUnimplementedException("preadv");
        }
        return CAPIO_TO_KERNEL;
    })
    FS_MODE({
        if (offset >= -1) {
            capio_wait_for_data_fs(fd, offset, capio_iov_length(iov, iovcnt), capio_tid());
        }
        return CAPIO_TO_KERNEL;
    })
}
#endif
