#ifndef CAPIO_POSIX_HANDLERS_DIRECTORY_HANDLERS_HPP
#define CAPIO_POSIX_HANDLERS_DIRECTORY_HANDLERS_HPP

#include <string_view>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

class DirectoryHandlers {
  public:
#if defined(SYS_mkdir) || defined(SYS_mkdirat) || defined(SYS_rmdir)

    static CPResult_t capio_mkdirat(int dirfd, const std::string_view &pathname, mode_t mode,
                                    long tid);

    static CPResult_t capio_rmdir(const std::string_view &pathname, long tid);

#endif // SYS_mkdir || SYS_mkdirat || SYS_rmdir

#if defined(SYS_unlink) || defined(SYS_unlinkat)

    static CPResult_t capio_unlink_abs(const std::filesystem::path &abs_path, long tid,
                                       bool is_dir);

    static CPResult_t capio_unlinkat(int dirfd, const std::string_view &pathname, int flags,
                                     long tid);

#endif // SYS_unlink || SYS_unlinkat

#if defined(SYS_chdir) || defined(SYS_fchdir)

    /* CAPIO's working directory, after the kernel changed its own. */
    static void follow_kernel_current_dir();
#endif

#if defined(SYS_chdir)
    static CPResult_t capio_chdir(const std::string_view pathname);
#endif

#if defined(SYS_fchdir)
    static CPResult_t capio_fchdir(const int fd);
#endif

    static CPResult_t capio_renameat2(const int old_dirfd, const char *old_name,
                                      const int new_dirfd, const char *new_name, const long flags);

#if defined(SYS_getcwd)
    static CPResult_t capio_getcwd(char *buf, const size_t size);
#endif

    static CPResult_t capio_getdents(const int fd, struct linux_dirent64 *buffer,
                                     const off64_t count, const bool is64bit);
};

#endif
