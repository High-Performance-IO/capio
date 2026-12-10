#ifndef CAPIO_POSIX_HANDLERS_GETCWD_HPP
#define CAPIO_POSIX_HANDLERS_GETCWD_HPP
#include "utils/tid.hpp"
#include "utils/types.hpp"

#if defined(SYS_getcwd)

CPResult_t getcwd_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
    FS_MODE({ return CAPIO_TO_KERNEL; })
    auto buf  = reinterpret_cast<char *>(arg0);
    auto size = static_cast<size_t>(arg1);
    START_LOG(capio_tid(), "call(buf=0x%08x, size=%ld)", buf, size);

    const std::filesystem::path &cwd = get_current_dir();

    /*
     * Returning control to the kernel when current directory is
     * not a CAPIO path helps to solve timing issues with network
     * file systems such as NFS.
     */
    if (!is_capio_path(cwd)) {
        return CAPIO_TO_KERNEL;
    }

    const size_t length = cwd.native().length();
    if ((length + 1) * sizeof(char) > size) {
        return -ERANGE;
    }
    LOG("CWD: %s", cwd.c_str());
    cwd.native().copy(buf, size);
    buf[length] = '\0';
    return static_cast<long>(length) + 1;
}

#endif // SYS_getcwd
#endif // CAPIO_POSIX_HANDLERS_GETCWD_HPP
