/**
 * @file capio_read.cpp
 * @brief Implementation of CapioRead for read, readv, pread, preadv, and preadv2 system calls.
 */

#include "handlers/capio_read.hpp"

#include <algorithm>
#include <climits>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/uio.h>

#include "common/constants.hpp"

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/kernel.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

// clang-format off: each variant keeps one of the two lines
CPResult_t CapioRead::read(const int fd, void *buffer, const off64_t count) {
    MEMORY_MODE({ return readMemory(fd, buffer, count); })
    FS_MODE({ return readFs(fd, buffer, count); })
}

CPResult_t CapioRead::readv(const int fd, const struct iovec *iov, const int iovcnt) {
    MEMORY_MODE({ return readvMemory(fd, iov, iovcnt); })
    FS_MODE({ return readvFs(fd, iov, iovcnt); })
} // clang-format on

CPResult_t CapioRead::pread(const int fd, [[maybe_unused]] const off64_t count,
                            [[maybe_unused]] const off64_t offset) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, count=%ld, offset=%ld)", fd, count, offset);

    MEMORY_MODE({
        if (fd_table->isFile(fd)) {
            throw CapioUnimplementedException("pread");
        }
    })
    FS_MODE({
        // A negative offset is EINVAL, from the kernel
        if (offset >= 0) {
            waitForDataFs(fd, offset, count);
        }
    })
    return CAPIO_TO_KERNEL;
}

CPResult_t CapioRead::preadv(const int fd, [[maybe_unused]] const struct iovec *iov,
                             [[maybe_unused]] const int iovcnt,
                             [[maybe_unused]] const off64_t offset) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, iovcnt=%d, offset=%ld)", fd, iovcnt,
              offset);

    MEMORY_MODE({
        if (fd_table->isFile(fd)) {
            throw CapioUnimplementedException("preadv");
        }
    })
    FS_MODE({
        if (offset >= -1) {
            waitForDataFs(fd, offset, iovLength(iov, iovcnt));
        }
    })
    return CAPIO_TO_KERNEL;
}

CPResult_t CapioRead::readMemory(int fd, void *buffer, off64_t count) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, buf=0x%08x, count=%ld)", fd, buffer, count);

    if (fd_table->isFile(fd)) {
        const int flags = fd_table->flags(fd);
        const int mode  = flags & O_ACCMODE;
        if ((flags & O_PATH) != 0 || (mode != O_RDONLY && mode != O_RDWR)) {
            return -EBADF;
        }
        return cache->read(fd, buffer, count);
    } else {
        return CAPIO_TO_KERNEL;
    }
}

CPResult_t CapioRead::readvMemory(int fd, const struct iovec *iov, int iovcnt) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, iov=0x%08x, iovcnt=%d)", fd, iov, iovcnt);

    if (fd_table->isFile(fd)) {
        const int flags = fd_table->flags(fd);
        const int mode  = flags & O_ACCMODE;
        if ((flags & O_PATH) != 0 || (mode != O_RDONLY && mode != O_RDWR)) {
            return -EBADF;
        }
        if (iovcnt < 0 || iovcnt > IOV_MAX) {
            return -EINVAL;
        }
        if (iovcnt == 0) {
            return 0;
        }
        if (iov == nullptr) {
            return -EFAULT;
        }
        LOG("fd %d exists and is a capio fd", fd);
        ssize_t tot_bytes = 0;
        LOG("iov setup completed. starting read request loop");
        for (int i = 0; i < iovcnt; ++i) {
            if (iov[i].iov_len != 0) {
                const off64_t bytes = cache->read(fd, iov[i].iov_base, iov[i].iov_len);
                if (bytes < 0) {
                    return tot_bytes > 0 ? tot_bytes : bytes;
                }
                tot_bytes += bytes;
            }
        }
        return tot_bytes;
    } else {
        LOG("fd %d is not a capio fd", fd);
        return CAPIO_TO_KERNEL;
    }
}

void CapioRead::waitForDataFs(int fd, off64_t offset, off64_t count) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, offset=%ld, count=%ld)", fd, offset, count);

    if (!fd_table->isFile(fd) || (fd_table->flags(fd) & O_ACCMODE) == O_WRONLY) {
        return; // not CAPIO, or a writer (fopen(..., "a") seeks to the end)
    }
    if (offset < 0) {
        offset = std::max<long>(Kernel::lseek(fd, 0, SEEK_CUR), 0);
    }
    const off64_t end_of_read = count > LLONG_MAX - offset ? LLONG_MAX : offset + count;
    if (cache->hasData(fd, end_of_read)) {
        return;
    }
    // fstat asks the file system for the size, which is slow on a file that another node is
    // writing: only a call that may have to wait makes it
    if (struct stat info{}; Kernel::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
        return; // nothing that streams
    }
    cache->waitForData(fd, end_of_read);
}

CPResult_t CapioRead::readFs(int fd, void *buffer, off64_t count) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, buf=0x%08x, count=%ld)", fd, buffer, count);
    waitForDataFs(fd, -1, count);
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

CPResult_t CapioRead::readvFs(int fd, const struct iovec *iov, int iovcnt) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, iovcnt=%d)", fd, iovcnt);
    return readFs(fd, nullptr, iovLength(iov, iovcnt));
}
