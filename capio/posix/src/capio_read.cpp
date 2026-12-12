#include "handlers/capio_read.hpp"

#include <algorithm>
#include <climits>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>

#include "common/constants.hpp"

#include "utils/common.hpp"
#include "utils/data.hpp"
#include "utils/filesystem.hpp"
#include "utils/tid.hpp"

// clang-format off: each variant keeps one of the two lines
CPResult_t CapioRead::read(const int fd, void *buffer, const off64_t count, const long tid) {
    MEMORY_MODE({ return readMemory(fd, buffer, count, tid); })
    FS_MODE({ return readFs(fd, buffer, count, tid); })
}

CPResult_t CapioRead::readv(const int fd, const struct iovec *iov, const int iovcnt,
                            const long tid) {
    MEMORY_MODE({ return readvMemory(fd, iov, iovcnt, tid); })
    FS_MODE({ return readvFs(fd, iov, iovcnt, tid); })
} // clang-format on

CPResult_t CapioRead::pread(const int fd, [[maybe_unused]] const off64_t count,
                            [[maybe_unused]] const off64_t offset, const long tid) {
    START_LOG(tid, "call(fd=%d, count=%ld, offset=%ld)", fd, count, offset);

    MEMORY_MODE({
        if (fd_table->contains(fd)) {
            throw CapioUnimplementedException("pread");
        }
        return CAPIO_TO_KERNEL;
    })
    FS_MODE({
        // A negative offset is EINVAL, from the kernel
        if (offset >= 0) {
            waitForDataFs(fd, offset, count, tid);
        }
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t CapioRead::preadv(const int fd, [[maybe_unused]] const struct iovec *iov,
                             [[maybe_unused]] const int iovcnt,
                             [[maybe_unused]] const off64_t offset, const long tid) {
    START_LOG(tid, "call(fd=%d, iovcnt=%d, offset=%ld)", fd, iovcnt, offset);

    MEMORY_MODE({
        if (fd_table->contains(fd)) {
            throw CapioUnimplementedException("preadv");
        }
        return CAPIO_TO_KERNEL;
    })
    FS_MODE({
        if (offset >= -1) {
            waitForDataFs(fd, offset, iovLength(iov, iovcnt), tid);
        }
        return CAPIO_TO_KERNEL;
    })
}

CPResult_t CapioRead::readMemory(int fd, void *buffer, off64_t count, long tid) {
    START_LOG(tid, "call(fd=%d, buf=0x%08x, count=%ld)", fd, buffer, count);

    if (fd_table->contains(fd)) {
        return capio_cached_read(fd, buffer, count);
    } else {
        return CAPIO_TO_KERNEL;
    }
}

CPResult_t CapioRead::readvMemory(int fd, const struct iovec *iov, int iovcnt, long tid) {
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

void CapioRead::waitForDataFs(int fd, off64_t offset, off64_t count, long tid) {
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

CPResult_t CapioRead::readFs(int fd, void *buffer, off64_t count, long tid) {
    START_LOG(tid, "call(fd=%d, buf=0x%08x, count=%ld)", fd, buffer, count);
    waitForDataFs(fd, -1, count, tid);
    return CAPIO_TO_KERNEL;
}

off64_t CapioRead::iovLength(const struct iovec *iov, int iovcnt) {
    off64_t count = 0;
    for (int i = 0; i < iovcnt; ++i) {
        const auto length = static_cast<off64_t>(iov[i].iov_len);
        count             = length > LLONG_MAX - count ? LLONG_MAX : count + length;
    }
    return count;
}

CPResult_t CapioRead::readvFs(int fd, const struct iovec *iov, int iovcnt, long tid) {
    START_LOG(tid, "call(fd=%d, iovcnt=%d)", fd, iovcnt);
    return readFs(fd, nullptr, iovLength(iov, iovcnt), tid);
}
