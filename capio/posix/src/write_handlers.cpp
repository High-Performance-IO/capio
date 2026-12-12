#include "handlers/write_handlers.hpp"

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/data.hpp"
#include "utils/filesystem.hpp"
#include "utils/requests.hpp"
#include "utils/tid.hpp"
#include "utils/umask.hpp"

#if defined(SYS_write) || defined(SYS_writev)
CPResult_t WriteHandlers::capio_write(int fd, const void *buffer, off64_t count, long tid) {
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
#endif

#if defined(SYS_write) || defined(SYS_writev)
CPResult_t WriteHandlers::capio_writev(int fd, const struct iovec *iov, int iovcnt, long tid) {
    START_LOG(tid, "call(fd=%d, iov.iov_base=0x%08x, iov.iov_len=%ld, iovcnt=%d)", fd,
              iov->iov_base, iov->iov_len, iovcnt);

    if (fd_table->contains(fd)) {
        LOG("fd %d exists and is a capio fd", fd);
        off64_t tot_bytes = 0;
        LOG("iov setup completed. starting write request loop");
        for (int i = 0; i < iovcnt; ++i) {
            if (iov[i].iov_len != 0) {
                tot_bytes += *WriteHandlers::capio_write(fd, iov[i].iov_base, iov[i].iov_len, tid);
            }
        }
        return tot_bytes;
    } else {
        LOG("fd %d is not a capio fd", fd);
        return CAPIO_TO_KERNEL;
    }
}
#endif
