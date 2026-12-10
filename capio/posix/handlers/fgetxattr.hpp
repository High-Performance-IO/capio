#ifndef CAPIO_POSIX_HANDLERS_FGETXATTR_HPP
#define CAPIO_POSIX_HANDLERS_FGETXATTR_HPP

#include "utils/common.hpp"
#include "utils/filesystem.hpp"
#include "utils/tid.hpp"

/*
 * Extended attributes. In the FS variant the files are real, and the kernel answers without
 * waiting for a commit, as an attribute does not depend on the data. The memory variant does not
 * keep attributes: a CAPIO file has none (ENOTSUP, which tools such as ls and cp take as "no
 * attributes"), and any other file goes to the kernel.
 */

#if defined(SYS_getxattr)
CPResult_t getxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    // getxattr(path, name, value, size)
    [[maybe_unused]] const auto *path = reinterpret_cast<const char *>(arg0); // memory, log
    START_LOG(capio_tid(), "call(path=%s)", path);

    MEMORY_MODE({
        if (is_capio_path(capio_posix_realpath(path))) {
            return -ENOTSUP;
        }
    })
    return CAPIO_TO_KERNEL;
}
#endif

#if defined(SYS_lgetxattr)
CPResult_t lgetxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    // lgetxattr(path, name, value, size). CAPIO paths have no symlinks, so as getxattr
    [[maybe_unused]] const auto *path = reinterpret_cast<const char *>(arg0); // memory, log
    START_LOG(capio_tid(), "call(path=%s)", path);

    MEMORY_MODE({
        if (is_capio_path(capio_posix_realpath(path))) {
            return -ENOTSUP;
        }
    })
    return CAPIO_TO_KERNEL;
}
#endif

#if defined(SYS_flistxattr)
CPResult_t flistxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    // flistxattr(fd, list, size)
    [[maybe_unused]] const auto fd = static_cast<int>(arg0); // memory variant, and the log
    START_LOG(capio_tid(), "call(fd=%d)", fd);

    MEMORY_MODE({
        if (fd_table->contains(fd)) {
            return -ENOTSUP;
        }
    })
    return CAPIO_TO_KERNEL;
}
#endif

#if defined(SYS_fgetxattr)
CPResult_t fgetxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    // fgetxattr(fd, name, value, size). The memory variant uses them, and the log.
    [[maybe_unused]] const auto fd   = static_cast<int>(arg0);
    [[maybe_unused]] const auto name = std::string_view(reinterpret_cast<const char *>(arg1));
    START_LOG(capio_tid(), "call(fd=%d, name=%s)", fd, name.data());

    MEMORY_MODE({
        if (fd_table->contains(fd)) {
            // Asked by tools such as ls and cp: a CAPIO file has no access control list
            if (name == "system.posix_acl_access") {
                return -ENODATA;
            }
            throw CapioUnimplementedException("fgetxattr of " + std::string(name));
        }
    })
    return CAPIO_TO_KERNEL;
}
#endif

#endif // CAPIO_POSIX_HANDLERS_FGETXATTR_HPP
