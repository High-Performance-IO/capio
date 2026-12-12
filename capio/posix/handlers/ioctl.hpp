#ifndef CAPIO_POSIX_HANDLERS_IOCTL_HPP
#define CAPIO_POSIX_HANDLERS_IOCTL_HPP

#if defined(SYS_ioctl)

#include <linux/fs.h>

#include "handlers/capio_read.hpp"
#include "utils/tid.hpp"
#include "utils/types.hpp"

CPResult_t ioctl_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    [[maybe_unused]] const auto fd = static_cast<int>(arg0); // memory variant, and the log
    [[maybe_unused]] const auto request =
        static_cast<unsigned long>(arg1); // FS variant, and the log
    START_LOG(capio_tid(), "call(fd=%d, request=%lu)", fd, request);

    FS_MODE({
        // A real descriptor: the kernel runs it. FICLONE(dest, src) is an instant snapshot of src,
        // so it waits for its commit.
        int source = -1;
        if (request == FICLONE) {
            source = static_cast<int>(arg2);
        } else if (request == FICLONERANGE && arg2 != 0) {
            source =
                static_cast<int>(reinterpret_cast<const struct file_clone_range *>(arg2)->src_fd);
        }
        if (source >= 0) {
            CapioRead::waitForDataFs(source, 0, CAPIO_UNTIL_COMMIT_FS, capio_tid());
        }
        return CAPIO_TO_KERNEL;
    })

    MEMORY_MODE({
        // TODO: support ioctl on CAPIO files properly (e.g. FIONREAD, FICLONE) instead of ENOTTY
        if (fd_table->contains(fd)) {
            return -ENOTTY;
        }
        return CAPIO_TO_KERNEL;
    })
}

#endif // SYS_ioctl
#endif // CAPIO_POSIX_HANDLERS_IOCTL_HPP
