#include "handlers/capio_write.hpp"

#include <climits>
#include <fcntl.h>

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

CPResult_t CapioWrite::write(int fd, const void *buffer, off64_t count) {
    FS_MODE({ return CAPIO_TO_KERNEL; })
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, buf=0x%08x, count=%ld)", fd, buffer, count);

    if (fd_table->isFile(fd)) {
        const int flags = fd_table->flags(fd);
        const int mode  = flags & O_ACCMODE;
        if ((flags & O_PATH) != 0 || (mode != O_WRONLY && mode != O_RDWR)) {
            return -EBADF;
        }
        if (count > SSIZE_MAX) {
            ERR_EXIT("Capio does not support writes bigger than "
                     "SSIZE_MAX yet");
        }

        cache->write(fd, buffer, count);

        return count;
    } else {
        return CAPIO_TO_KERNEL;
    }
}

CPResult_t CapioWrite::writev(int fd, const struct iovec *iov, int iovcnt) {
    FS_MODE({ return CAPIO_TO_KERNEL; })
    START_LOG(ThreadContext::currentTid(),
              "call(fd=%d, iov.iov_base=0x%08x, iov.iov_len=%ld, iovcnt=%d)", fd, iov->iov_base,
              iov->iov_len, iovcnt);

    if (fd_table->isFile(fd)) {
        const int flags = fd_table->flags(fd);
        const int mode  = flags & O_ACCMODE;
        if ((flags & O_PATH) != 0 || (mode != O_WRONLY && mode != O_RDWR)) {
            return -EBADF;
        }
        LOG("fd %d exists and is a capio fd", fd);
        off64_t tot_bytes = 0;
        LOG("iov setup completed. starting write request loop");
        for (int i = 0; i < iovcnt; ++i) {
            if (iov[i].iov_len != 0) {
                tot_bytes += *write(fd, iov[i].iov_base, iov[i].iov_len);
            }
        }
        return tot_bytes;
    } else {
        LOG("fd %d is not a capio fd", fd);
        return CAPIO_TO_KERNEL;
    }
}
