#include "handlers/syscall_adapter.hpp"

#include "utils/cache.hpp"
#include "utils/common.hpp"
#include "utils/data.hpp"
#include "utils/filesystem.hpp"
#include "utils/requests.hpp"
#include "utils/tid.hpp"
#include "utils/umask.hpp"

#include "handlers/attribute_handlers.hpp"
#include "handlers/copy_handlers.hpp"
#include "handlers/descriptor_handlers.hpp"
#include "handlers/directory_handlers.hpp"
#include "handlers/open_handlers.hpp"
#include "handlers/process_handlers.hpp"
#include "handlers/read_handlers.hpp"
#include "handlers/seek_handlers.hpp"
#include "handlers/stat_handlers.hpp"
#include "handlers/write_handlers.hpp"
#include "utils/types.hpp"
#include <algorithm>
#include <array>

CPResult_t SyscallAdapter::not_handled_handler(long arg0, long arg1, long arg2, long arg3,
                                               long arg4, long arg5) {
    return CAPIO_TO_KERNEL;
}

#if defined(SYS_close)
CPResult_t SyscallAdapter::close_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    return DescriptorHandlers::capio_close(static_cast<int>(arg0));
}
#endif

#if defined(SYS_close_range)
CPResult_t SyscallAdapter::close_range_handler(long arg0, long arg1, long arg2, long arg3,
                                               long arg4, long arg5) {
    return DescriptorHandlers::capio_close_range(
        static_cast<unsigned>(arg0), static_cast<unsigned>(arg1), static_cast<unsigned>(arg2));
}
#endif

#if defined(SYS_dup) || defined(SYS_dup2) || defined(SYS_dup3)
CPResult_t SyscallAdapter::dup_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                       long arg5) {
    return DescriptorHandlers::capio_dup(static_cast<int>(arg0));
}
#endif

#if defined(SYS_dup) || defined(SYS_dup2) || defined(SYS_dup3)
#ifdef SYS_dup2
CPResult_t SyscallAdapter::dup2_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                        long arg5) {
    return DescriptorHandlers::capio_dup_onto(capio_tid(), static_cast<int>(arg0),
                                              static_cast<int>(arg1), 0, false);
}
#endif
#endif

#if defined(SYS_dup) || defined(SYS_dup2) || defined(SYS_dup3)
CPResult_t SyscallAdapter::dup3_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                        long arg5) {
    return DescriptorHandlers::capio_dup_onto(capio_tid(), static_cast<int>(arg0),
                                              static_cast<int>(arg1), static_cast<int>(arg2), true);
}
#endif

#if defined(SYS_fcntl)
CPResult_t SyscallAdapter::fcntl_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    return DescriptorHandlers::capio_fcntl(static_cast<int>(arg0), static_cast<int>(arg1), arg2);
}
#endif

#if defined(SYS_creat) || defined(SYS_open) || defined(SYS_openat)
CPResult_t SyscallAdapter::creat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));

    return OpenHandlers::capio_openat(AT_FDCWD, pathname, O_CREAT | O_WRONLY | O_TRUNC,
                                      static_cast<mode_t>(arg1), capio_tid());
}
#endif

#if defined(SYS_creat) || defined(SYS_open) || defined(SYS_openat)
CPResult_t SyscallAdapter::open_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                        long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));
    int flags = static_cast<int>(arg1);
    auto mode = static_cast<mode_t>(arg2);

    return OpenHandlers::capio_openat(AT_FDCWD, pathname, flags, mode, capio_tid());
}
#endif

#if defined(SYS_creat) || defined(SYS_open) || defined(SYS_openat)
CPResult_t SyscallAdapter::openat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    int dirfd = static_cast<int>(arg0);
    const std::string_view pathname(reinterpret_cast<const char *>(arg1));
    int flags = static_cast<int>(arg2);
    auto mode = static_cast<mode_t>(arg3);

    return OpenHandlers::capio_openat(dirfd, pathname, flags, mode, capio_tid());
}
#endif

#if defined(SYS_read) || defined(SYS_readv)
CPResult_t SyscallAdapter::read_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                        long arg5) {
    int fd       = static_cast<int>(arg0);
    void *buffer = reinterpret_cast<void *>(arg1);
    auto count   = static_cast<off64_t>(arg2);

    MEMORY_MODE({ return ReadHandlers::capio_read(fd, buffer, count, capio_tid()); })
    FS_MODE({ return ReadHandlers::capio_read_fs(fd, buffer, count, capio_tid()); })
}
#endif

#if defined(SYS_read) || defined(SYS_readv)
CPResult_t SyscallAdapter::readv_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    auto fd         = static_cast<int>(arg0);
    const auto *iov = reinterpret_cast<const struct iovec *>(arg1);
    auto iovcnt     = static_cast<int>(arg2);

    MEMORY_MODE({ return ReadHandlers::capio_readv(fd, iov, iovcnt, capio_tid()); })
    FS_MODE({ return ReadHandlers::capio_readv_fs(fd, iov, iovcnt, capio_tid()); })
}
#endif

#if defined(SYS_read) || defined(SYS_readv)
#ifdef SYS_pread64
CPResult_t SyscallAdapter::pread_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    return ReadHandlers::capio_pread(static_cast<int>(arg0), static_cast<off64_t>(arg2),
                                     static_cast<off64_t>(arg3));
}
#endif
#endif

#if defined(SYS_read) || defined(SYS_readv)
#if defined(SYS_preadv) || defined(SYS_preadv2)
CPResult_t SyscallAdapter::preadv_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    return ReadHandlers::capio_preadv(static_cast<int>(arg0),
                                      reinterpret_cast<const struct iovec *>(arg1),
                                      static_cast<int>(arg2), static_cast<off64_t>(arg3));
}
#endif
#endif

#if defined(SYS_write) || defined(SYS_writev)
CPResult_t SyscallAdapter::write_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    FS_MODE({ return CAPIO_TO_KERNEL; })
    auto fd         = static_cast<int>(arg0);
    const auto *buf = reinterpret_cast<const void *>(arg1);
    auto count      = static_cast<off64_t>(arg2);

    return WriteHandlers::capio_write(fd, buf, count, capio_tid());
}
#endif

#if defined(SYS_write) || defined(SYS_writev)
CPResult_t SyscallAdapter::writev_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    FS_MODE({ return CAPIO_TO_KERNEL; })
    auto fd         = static_cast<int>(arg0);
    const auto *iov = reinterpret_cast<const struct iovec *>(arg1);
    auto iovcnt     = static_cast<int>(arg2);

    return WriteHandlers::capio_writev(fd, iov, iovcnt, capio_tid());
}
#endif

#if defined(SYS_lseek)
CPResult_t SyscallAdapter::lseek_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    int fd      = static_cast<int>(arg0);
    auto offset = static_cast<off64_t>(arg1);
    int whence  = static_cast<int>(arg2);

    return SeekHandlers::capio_lseek(fd, offset, whence, capio_tid());
}
#endif

#if defined(SYS_copy_file_range)
CPResult_t SyscallAdapter::copy_file_range_handler(long arg0, long arg1, long arg2, long arg3,
                                                   long arg4, long arg5) {
    return CopyHandlers::capio_copy_file_range(
        static_cast<int>(arg0), reinterpret_cast<loff_t *>(arg1), static_cast<int>(arg2),
        reinterpret_cast<loff_t *>(arg3), static_cast<size_t>(arg4),
        static_cast<unsigned int>(arg5), capio_tid());
}
#endif

#if defined(SYS_splice) || defined(SYS_sendfile)
#ifdef SYS_splice
CPResult_t SyscallAdapter::splice_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    // splice(fd_in, off_in, fd_out, off_out, len, flags)
    const auto fd_in   = static_cast<int>(arg0);
    const auto *off_in = reinterpret_cast<const loff_t *>(arg1);
    const auto fd_out  = static_cast<int>(arg2);
    const auto len     = static_cast<size_t>(arg4);
    START_LOG(capio_tid(), "call(fd_in=%d, fd_out=%d, len=%zu)", fd_in, fd_out, len);

    return CopyHandlers::capio_in_kernel_copy(fd_in, off_in, len, fd_out);
}
#endif
#endif

#if defined(SYS_splice) || defined(SYS_sendfile)
#ifdef SYS_sendfile
CPResult_t SyscallAdapter::sendfile_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                            long arg5) {
    // sendfile(out_fd, in_fd, offset, count)
    const auto out_fd  = static_cast<int>(arg0);
    const auto in_fd   = static_cast<int>(arg1);
    const auto *offset = reinterpret_cast<const loff_t *>(arg2);
    const auto count   = static_cast<size_t>(arg3);
    START_LOG(capio_tid(), "call(out_fd=%d, in_fd=%d, count=%zu)", out_fd, in_fd, count);

    return CopyHandlers::capio_in_kernel_copy(in_fd, offset, count, out_fd);
}
#endif
#endif

#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)
CPResult_t SyscallAdapter::fstat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    auto fd   = static_cast<int>(arg0);
    auto *buf = reinterpret_cast<struct stat *>(arg1);

    return StatHandlers::capio_fstat(fd, buf, capio_tid());
}
#endif

#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)
CPResult_t SyscallAdapter::fstatat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                           long arg5) {
    // fstatat(dirfd, pathname, statbuf, flags)
    const auto dirfd = static_cast<int>(arg0);
    const auto *path = reinterpret_cast<const char *>(arg1);
    auto *statbuf    = reinterpret_cast<struct stat *>(arg2);
    const auto flags = static_cast<int>(arg3);
    START_LOG(capio_tid(), "call(dirfd=%d, path=%s, flags=%d)", dirfd,
              path != nullptr ? path : "(null)", flags);

    // A null path fails with EFAULT, from the kernel. With AT_EMPTY_PATH a null path is the empty
    // one (Linux 6.11): the file of dirfd. A null buffer fails with EFAULT once the file is found.
    if (path == nullptr && (flags & AT_EMPTY_PATH) == 0) {
        return CAPIO_TO_KERNEL;
    }
    return StatHandlers::capio_fstatat(dirfd, path != nullptr ? path : "", statbuf, flags,
                                       capio_tid());
}
#endif

#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)
CPResult_t SyscallAdapter::lstat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    // lstat(pathname, statbuf)
    const auto *path = reinterpret_cast<const char *>(arg0);
    auto *buf        = reinterpret_cast<struct stat *>(arg1);
    START_LOG(capio_tid(), "call(path=%s)", path != nullptr ? path : "(null)");

    // A null path fails with EFAULT, from the kernel, and a null buffer once the file is found
    if (path == nullptr) {
        return CAPIO_TO_KERNEL;
    }
    return StatHandlers::capio_lstat_wrapper(path, buf, capio_tid());
}
#endif

#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)
CPResult_t SyscallAdapter::stat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                        long arg5) {
    // stat(pathname, statbuf)
    const auto *path = reinterpret_cast<const char *>(arg0);
    auto *buf        = reinterpret_cast<struct stat *>(arg1);
    START_LOG(capio_tid(), "call(path=%s)", path != nullptr ? path : "(null)");

    // A null path fails with EFAULT, from the kernel, and a null buffer once the file is found
    if (path == nullptr) {
        return CAPIO_TO_KERNEL;
    }
    return StatHandlers::capio_lstat_wrapper(path, buf, capio_tid());
}
#endif

#if defined(SYS_statx)
CPResult_t SyscallAdapter::statx_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    // statx(dirfd, pathname, flags, mask, statxbuf)
    const auto dirfd = static_cast<int>(arg0);
    const auto *path = reinterpret_cast<const char *>(arg1);
    const auto flags = static_cast<int>(arg2);
    const auto mask  = static_cast<int>(arg3);
    auto *buf        = reinterpret_cast<struct statx *>(arg4);
    START_LOG(capio_tid(), "call(dirfd=%d, path=%s, flags=%d, mask=%d)", dirfd,
              path != nullptr ? path : "(null)", flags, mask);

    // A null path or buffer fails with EFAULT, from the kernel. With AT_EMPTY_PATH a null path is
    // the empty one (Linux 6.11): the file of dirfd.
    if ((path == nullptr && (flags & AT_EMPTY_PATH) == 0) || buf == nullptr) {
        return CAPIO_TO_KERNEL;
    }
    return StatHandlers::capio_statx(dirfd, path != nullptr ? path : "", flags, mask, buf,
                                     capio_tid());
}
#endif

#if defined(SYS_fstatfs)
CPResult_t SyscallAdapter::fstatfs_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                           long arg5) {
    return StatHandlers::capio_fstatfs(static_cast<int>(arg0),
                                       reinterpret_cast<struct statfs *>(arg1));
}
#endif

#if defined(SYS_access) || defined(SYS_faccessat) || defined(SYS_faccessat2)
CPResult_t SyscallAdapter::access_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));
    auto mode = static_cast<mode_t>(arg1);

    return StatHandlers::capio_faccessat(AT_FDCWD, pathname, mode, 0, capio_tid());
}
#endif

#if defined(SYS_access) || defined(SYS_faccessat) || defined(SYS_faccessat2)
CPResult_t SyscallAdapter::faccessat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                             long arg5) {
    auto dirfd = static_cast<int>(arg0);
    const std::string_view pathname(reinterpret_cast<const char *>(arg1));
    auto mode  = static_cast<mode_t>(arg2);
    auto flags = static_cast<int>(arg3);

    return StatHandlers::capio_faccessat(dirfd, pathname, mode, flags, capio_tid());
}
#endif

CPResult_t SyscallAdapter::fchmod_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    return AttributeHandlers::capio_fchmod(static_cast<int>(arg0),
                                           static_cast<mode_t>(arg1) & 07777);
}

CPResult_t SyscallAdapter::chmod_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    return AttributeHandlers::capio_change_metadata(
        AT_FDCWD, reinterpret_cast<const char *>(arg0), 0, capio_tid(),
        static_cast<mode_t>(arg1) & 07777, CAPIO_ATTRIBUTE_UNCHANGED, CAPIO_ATTRIBUTE_UNCHANGED);
}

CPResult_t SyscallAdapter::fchmodat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                            long arg5) {
    // The kernel's fchmodat has no flags argument: fchmodat2 added it.
    return AttributeHandlers::capio_change_metadata(
        static_cast<int>(arg0), reinterpret_cast<const char *>(arg1), 0, capio_tid(),
        static_cast<mode_t>(arg2) & 07777, CAPIO_ATTRIBUTE_UNCHANGED, CAPIO_ATTRIBUTE_UNCHANGED);
}

CPResult_t SyscallAdapter::fchown_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    return AttributeHandlers::capio_fchown(static_cast<int>(arg0), static_cast<uid_t>(arg1),
                                           static_cast<gid_t>(arg2));
}

CPResult_t SyscallAdapter::chown_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    return AttributeHandlers::capio_change_metadata(
        AT_FDCWD, reinterpret_cast<const char *>(arg0), 0, capio_tid(), CAPIO_ATTRIBUTE_UNCHANGED,
        static_cast<uid_t>(arg1), static_cast<gid_t>(arg2));
}

CPResult_t SyscallAdapter::fchownat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                            long arg5) {
    return AttributeHandlers::capio_change_metadata(
        static_cast<int>(arg0), reinterpret_cast<const char *>(arg1), static_cast<int>(arg4),
        capio_tid(), CAPIO_ATTRIBUTE_UNCHANGED, static_cast<uid_t>(arg2), static_cast<gid_t>(arg3));
}

#if defined(SYS_getxattr)
CPResult_t SyscallAdapter::getxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                            long arg5) {
    return AttributeHandlers::capio_getxattr(reinterpret_cast<const char *>(arg0));
}
#endif

#if defined(SYS_lgetxattr)
CPResult_t SyscallAdapter::lgetxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                             long arg5) {
    return AttributeHandlers::capio_lgetxattr(reinterpret_cast<const char *>(arg0));
}
#endif

#if defined(SYS_flistxattr)
CPResult_t SyscallAdapter::flistxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                              long arg5) {
    return AttributeHandlers::capio_flistxattr(static_cast<int>(arg0));
}
#endif

#if defined(SYS_fgetxattr)
CPResult_t SyscallAdapter::fgetxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                             long arg5) {
    return AttributeHandlers::capio_fgetxattr(static_cast<int>(arg0),
                                              reinterpret_cast<const char *>(arg1));
}
#endif

#if defined(SYS_mkdir) || defined(SYS_mkdirat) || defined(SYS_rmdir)
CPResult_t SyscallAdapter::mkdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));
    auto mode = static_cast<mode_t>(arg1);

    return DirectoryHandlers::capio_mkdirat(AT_FDCWD, pathname, mode, capio_tid());
}
#endif

#if defined(SYS_mkdir) || defined(SYS_mkdirat) || defined(SYS_rmdir)
CPResult_t SyscallAdapter::mkdirat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                           long arg5) {
    int dirfd = static_cast<int>(arg0);
    const std::string_view pathname(reinterpret_cast<const char *>(arg1));
    auto mode = static_cast<mode_t>(arg2);

    return DirectoryHandlers::capio_mkdirat(dirfd, pathname, mode, capio_tid());
}
#endif

#if defined(SYS_mkdir) || defined(SYS_mkdirat) || defined(SYS_rmdir)
CPResult_t SyscallAdapter::rmdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));

    return DirectoryHandlers::capio_rmdir(pathname, capio_tid());
}
#endif

#if defined(SYS_unlink) || defined(SYS_unlinkat)
CPResult_t SyscallAdapter::unlink_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    const std::string_view pathname(reinterpret_cast<const char *>(arg0));

    return DirectoryHandlers::capio_unlinkat(AT_FDCWD, pathname, 0, capio_tid());
}
#endif

#if defined(SYS_unlink) || defined(SYS_unlinkat)
CPResult_t SyscallAdapter::unlinkat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                            long arg5) {
    int dirfd = static_cast<int>(arg0);
    const std::string_view pathname(reinterpret_cast<const char *>(arg1));
    int flags = static_cast<int>(arg2);

    return DirectoryHandlers::capio_unlinkat(dirfd, pathname, flags, capio_tid());
}
#endif

CPResult_t SyscallAdapter::renameat2_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                             long arg5) {
    return DirectoryHandlers::capio_renameat2(
        static_cast<int>(arg0), reinterpret_cast<const char *>(arg1), static_cast<int>(arg2),
        reinterpret_cast<const char *>(arg3), arg4);
}

CPResult_t SyscallAdapter::rename_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    // Force flags to zero to ensure that spurious data is being passed to handler
    return renameat2_handler(AT_FDCWD, arg0, AT_FDCWD, arg1, 0, 0);
}

CPResult_t SyscallAdapter::renameat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                            long arg5) {
    // Force flags to zero to ensure that spurious data is being passed to handler
    return renameat2_handler(arg0, arg1, arg2, arg3, 0, arg5);
}

#if defined(SYS_getdents) || defined(SYS_getdents64)
CPResult_t SyscallAdapter::getdents_handler_impl(long arg0, long arg1, long arg2, bool is64bit) {
    return DirectoryHandlers::capio_getdents(static_cast<int>(arg0),
                                             reinterpret_cast<struct linux_dirent64 *>(arg1),
                                             static_cast<off64_t>(arg2), is64bit);
}
#endif

#if defined(SYS_getdents) || defined(SYS_getdents64)
CPResult_t SyscallAdapter::getdents_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                            long arg5) {
    return getdents_handler_impl(arg0, arg1, arg2, false);
}
#endif

#if defined(SYS_getdents) || defined(SYS_getdents64)
CPResult_t SyscallAdapter::getdents64_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                              long arg5) {
    return getdents_handler_impl(arg0, arg1, arg2, true);
}
#endif

#if defined(SYS_chdir)
CPResult_t SyscallAdapter::chdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    return DirectoryHandlers::capio_chdir(reinterpret_cast<const char *>(arg0));
}
#endif

#if defined(SYS_fchdir)
CPResult_t SyscallAdapter::fchdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    return DirectoryHandlers::capio_fchdir(static_cast<int>(arg0));
}
#endif

#if defined(SYS_getcwd)
CPResult_t SyscallAdapter::getcwd_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    return DirectoryHandlers::capio_getcwd(reinterpret_cast<char *>(arg0),
                                           static_cast<size_t>(arg1));
}
#endif

#if defined(SYS_fork)
CPResult_t SyscallAdapter::fork_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                        long arg5) {
    return ProcessHandlers::capio_fork();
}
#endif

#if defined(SYS_execve)
CPResult_t SyscallAdapter::execve_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5) {
    return ProcessHandlers::capio_execve();
}
#endif

#if defined(SYS_exit) || defined(SYS_exit_group)
CPResult_t SyscallAdapter::exit_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                        long arg5) {
    ProcessHandlers::capio_exit(capio_tid(), false);
    return CAPIO_TO_KERNEL;
}
#endif

#if defined(SYS_exit) || defined(SYS_exit_group)
CPResult_t SyscallAdapter::exit_group_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                              long arg5) {
    ProcessHandlers::capio_exit(capio_tid(), true);
    return CAPIO_TO_KERNEL;
}
#endif

#if defined(SYS_umask)
CPResult_t SyscallAdapter::umask_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    return ProcessHandlers::capio_set_umask(static_cast<mode_t>(arg0));
}
#endif

#if defined(SYS_ioctl)
CPResult_t SyscallAdapter::ioctl_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5) {
    return ProcessHandlers::capio_ioctl(static_cast<int>(arg0), static_cast<unsigned long>(arg1),
                                        arg2);
}
#endif

#if defined(SYS_sync_file_range) || defined(SYS_sync_file_range2)
CPResult_t SyscallAdapter::sync_file_range_handler(long arg0, long arg1, long arg2, long arg3,
                                                   long arg4, long arg5) {
    return ProcessHandlers::capio_sync_file_range(static_cast<int>(arg0));
}
#endif
