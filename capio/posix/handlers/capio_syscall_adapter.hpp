#ifndef CAPIO_POSIX_HANDLERS_CAPIO_SYSCALL_ADAPTER_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_SYSCALL_ADAPTER_HPP

#include <algorithm>
#include <array>
#include <string_view>

#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "handlers/capio_close.hpp"
#include "handlers/capio_copy.hpp"
#include "handlers/capio_descriptor.hpp"
#include "handlers/capio_directory.hpp"
#include "handlers/capio_metadata.hpp"
#include "handlers/capio_open.hpp"
#include "handlers/capio_process.hpp"
#include "handlers/capio_read.hpp"
#include "handlers/capio_seek.hpp"
#include "handlers/capio_stat.hpp"
#include "handlers/capio_write.hpp"

#include "utils/tid.hpp"
#include "utils/types.hpp"

/**
 * The level between the hook and the classes that do the work: for each system call that CAPIO
 * handles, a member takes the six raw arguments of the call, casts them and calls the class. It
 * also builds the table that the hook looks the calls up in.
 *
 * Every member has the signature of CPHandler_t: its parameters are the arguments of the system
 * call, as the kernel gets them, and it returns the result of the call, or CAPIO_TO_KERNEL if the
 * kernel must run it. The members exist on every architecture; the table registers those of the
 * system calls the architecture has.
 */
class CapioSyscallAdapter {
    /**
     * The entry of the system calls that CAPIO does not handle.
     *
     * @param arg0 unused
     * @param arg1 unused
     * @param arg2 unused
     * @param arg3 unused
     * @param arg4 unused
     * @param arg5 unused
     * @return CAPIO_TO_KERNEL
     */
    static CPResult_t notHandled(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CAPIO_TO_KERNEL;
    }

  public:
    /// @brief The size of the syscall table: one past the largest system call number in it
    static constexpr long nrSyscalls = 1 + std::max({
#ifdef SYS_access
                                               SYS_access,
#endif
#ifdef SYS_chdir
                                               SYS_chdir,
#endif
#ifdef SYS_fchdir
                                               SYS_fchdir,
#endif
#ifdef SYS_chmod
                                               SYS_chmod,
#endif
#ifdef SYS_chown
                                               SYS_chown,
#endif
#ifdef SYS_close
                                               SYS_close,
#endif
#ifdef SYS_close_range
                                               SYS_close_range,
#endif
#ifdef SYS_copy_file_range
                                               SYS_copy_file_range,
#endif
#ifdef SYS_creat
                                               SYS_creat,
#endif
#ifdef SYS_dup
                                               SYS_dup,
#endif
#ifdef SYS_dup2
                                               SYS_dup2,
#endif
#ifdef SYS_dup3
                                               SYS_dup3,
#endif
#ifdef SYS_execve
                                               SYS_execve,
#endif
#ifdef SYS_exit
                                               SYS_exit,
#endif
#ifdef SYS_exit_group
                                               SYS_exit_group,
#endif
#ifdef SYS_faccessat
                                               SYS_faccessat,
#endif
#ifdef SYS_faccessat2
                                               SYS_faccessat2,
#endif
#ifdef SYS_fcntl
                                               SYS_fcntl,
#endif
#ifdef SYS_fgetxattr
                                               SYS_fgetxattr,
#endif
#ifdef SYS_flistxattr
                                               SYS_flistxattr,
#endif
#ifdef SYS_fork
                                               SYS_fork,
#endif
#ifdef SYS_fstat
                                               SYS_fstat,
#endif
#ifdef SYS_fstatfs
                                               SYS_fstatfs,
#endif
#ifdef SYS_getcwd
                                               SYS_getcwd,
#endif
#ifdef SYS_getdents
                                               SYS_getdents,
#endif
#ifdef SYS_getdents64
                                               SYS_getdents64,
#endif
#ifdef SYS_getxattr
                                               SYS_getxattr,
#endif
#ifdef SYS_ioctl
                                               SYS_ioctl,
#endif
#ifdef SYS_lgetxattr
                                               SYS_lgetxattr,
#endif
#ifdef SYS_lseek
                                               SYS_lseek,
#endif
#ifdef SYS_lstat
                                               SYS_lstat,
#endif
#ifdef SYS_mkdir
                                               SYS_mkdir,
#endif
#ifdef SYS_mkdirat
                                               SYS_mkdirat,
#endif
#ifdef SYS_newfstatat
                                               SYS_newfstatat,
#endif
#ifdef SYS_open
                                               SYS_open,
#endif
#ifdef SYS_openat
                                               SYS_openat,
#endif
#ifdef SYS_pread64
                                               SYS_pread64,
#endif
#ifdef SYS_preadv
                                               SYS_preadv,
#endif
#ifdef SYS_preadv2
                                               SYS_preadv2,
#endif
#ifdef SYS_read
                                               SYS_read,
#endif
#ifdef SYS_readv
                                               SYS_readv,
#endif
#ifdef SYS_rename
                                               SYS_rename,
#endif
#ifdef SYS_rmdir
                                               SYS_rmdir,
#endif
#ifdef SYS_sendfile
                                               SYS_sendfile,
#endif
#ifdef SYS_splice
                                               SYS_splice,
#endif
#ifdef SYS_stat
                                               SYS_stat,
#endif
#ifdef SYS_statx
                                               SYS_statx,
#endif
#ifdef SYS_sync_file_range
                                               SYS_sync_file_range,
#endif
#ifdef SYS_sync_file_range2
                                               SYS_sync_file_range2,
#endif
#ifdef SYS_umask
                                               SYS_umask,
#endif
#ifdef SYS_unlink
                                               SYS_unlink,
#endif
#ifdef SYS_unlinkat
                                               SYS_unlinkat,
#endif
#ifdef SYS_write
                                               SYS_write,
#endif
#ifdef SYS_writev
                                               SYS_writev,
#endif
                                           });

    /**
     * access(pathname, mode).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t access(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::access(reinterpret_cast<const char *>(arg0), static_cast<mode_t>(arg1),
                                 capio_tid());
    }

    /**
     * faccessat(dirfd, pathname, mode) and faccessat2(dirfd, pathname, mode, flags).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t faccessat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::faccessat(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                    static_cast<mode_t>(arg2), static_cast<int>(arg3), capio_tid());
    }

    /**
     * chdir(pathname).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t chdir(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::chdir(std::string_view(reinterpret_cast<const char *>(arg0)));
    }

    /**
     * fchdir(fd).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t fchdir(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::fchdir(static_cast<int>(arg0));
    }

    /**
     * chmod(pathname, mode).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t chmod(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::chmod(reinterpret_cast<const char *>(arg0), static_cast<mode_t>(arg1),
                                    capio_tid());
    }

    /**
     * fchmod(fd, mode).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t fchmod(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::fchmod(static_cast<int>(arg0), static_cast<mode_t>(arg1),
                                     capio_tid());
    }

    /**
     * fchmodat(dirfd, pathname, mode).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t fchmodat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::fchmodat(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                       static_cast<mode_t>(arg2), capio_tid());
    }

    /**
     * chown(pathname, owner, group).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t chown(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::chown(reinterpret_cast<const char *>(arg0), static_cast<uid_t>(arg1),
                                    static_cast<gid_t>(arg2), capio_tid());
    }

    /**
     * fchown(fd, owner, group).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t fchown(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::fchown(static_cast<int>(arg0), static_cast<uid_t>(arg1),
                                     static_cast<gid_t>(arg2), capio_tid());
    }

    /**
     * fchownat(dirfd, pathname, owner, group, flags).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t fchownat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::fchownat(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                       static_cast<uid_t>(arg2), static_cast<gid_t>(arg3),
                                       static_cast<int>(arg4), capio_tid());
    }

    /**
     * close(fd).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t close(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioClose::close(static_cast<int>(arg0));
    }

    /**
     * close_range(first, last, flags).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t closeRange(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioClose::closeRange(static_cast<unsigned>(arg0), static_cast<unsigned>(arg1),
                                      static_cast<unsigned>(arg2));
    }

    /**
     * copy_file_range(fd_in, off_in, fd_out, off_out, len, flags).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t copyFileRange(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5) {
        return CapioCopy::copyFileRange(static_cast<int>(arg0), reinterpret_cast<loff_t *>(arg1),
                                        static_cast<int>(arg2), reinterpret_cast<loff_t *>(arg3),
                                        static_cast<size_t>(arg4), static_cast<unsigned int>(arg5),
                                        capio_tid());
    }

    /**
     * splice(fd_in, off_in, fd_out, off_out, len, flags).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t splice(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioCopy::splice(static_cast<int>(arg0), reinterpret_cast<const loff_t *>(arg1),
                                 static_cast<int>(arg2), static_cast<size_t>(arg4), capio_tid());
    }

    /**
     * sendfile(out_fd, in_fd, offset, count).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t sendfile(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioCopy::sendfile(static_cast<int>(arg0), static_cast<int>(arg1),
                                   reinterpret_cast<const loff_t *>(arg2),
                                   static_cast<size_t>(arg3), capio_tid());
    }

    /**
     * dup(oldfd).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t dup(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDescriptor::dup(static_cast<int>(arg0));
    }

    /**
     * dup2(oldfd, newfd).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t dup2(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDescriptor::dupOnto(capio_tid(), static_cast<int>(arg0), static_cast<int>(arg1),
                                        0, false);
    }

    /**
     * dup3(oldfd, newfd, flags).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t dup3(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDescriptor::dupOnto(capio_tid(), static_cast<int>(arg0), static_cast<int>(arg1),
                                        static_cast<int>(arg2), true);
    }

    /**
     * fcntl(fd, cmd, arg).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t fcntl(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDescriptor::fcntl(static_cast<int>(arg0), static_cast<int>(arg1), arg2);
    }

    /**
     * execve(pathname, argv, envp).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t execve(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::execve();
    }

    /**
     * exit(status).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t exit(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::exit(capio_tid());
    }

    /**
     * exit_group(status).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t exitGroup(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::exitGroup(capio_tid());
    }

    /**
     * fork().
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t fork(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::fork();
    }

    /**
     * ioctl(fd, request, arg).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t ioctl(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::ioctl(static_cast<int>(arg0), static_cast<unsigned long>(arg1), arg2);
    }

    /**
     * sync_file_range and sync_file_range2, which both take the descriptor first.
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t syncFileRange(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5) {
        return CapioProcess::syncFileRange(static_cast<int>(arg0));
    }

    /**
     * umask(mask).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t umask(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::umask(static_cast<mode_t>(arg0));
    }

    /**
     * getcwd(buf, size).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t getcwd(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::getcwd(reinterpret_cast<char *>(arg0), static_cast<size_t>(arg1));
    }

    /**
     * getdents(fd, dirp, count).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t getdents(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::getdents(static_cast<int>(arg0),
                                        reinterpret_cast<linux_dirent64 *>(arg1),
                                        static_cast<off64_t>(arg2));
    }

    /**
     * getdents64(fd, dirp, count).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t getdents64(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::getdents64(static_cast<int>(arg0),
                                          reinterpret_cast<linux_dirent64 *>(arg1),
                                          static_cast<off64_t>(arg2));
    }

    /**
     * mkdir(pathname, mode).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t mkdir(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::mkdir(std::string_view(reinterpret_cast<const char *>(arg0)),
                                     static_cast<mode_t>(arg1), capio_tid());
    }

    /**
     * mkdirat(dirfd, pathname, mode).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t mkdirAt(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::mkdirAt(static_cast<int>(arg0),
                                       std::string_view(reinterpret_cast<const char *>(arg1)),
                                       static_cast<mode_t>(arg2), capio_tid());
    }

    /**
     * rmdir(pathname).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t rmdir(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::rmdir(std::string_view(reinterpret_cast<const char *>(arg0)),
                                     capio_tid());
    }

    /**
     * unlink(pathname).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t unlink(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::unlink(std::string_view(reinterpret_cast<const char *>(arg0)),
                                      capio_tid());
    }

    /**
     * unlinkat(dirfd, pathname, flags).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t unlinkAt(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::unlinkAt(static_cast<int>(arg0),
                                        std::string_view(reinterpret_cast<const char *>(arg1)),
                                        static_cast<int>(arg2), capio_tid());
    }

    /**
     * rename(oldpath, newpath).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t rename(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::rename(reinterpret_cast<const char *>(arg0),
                                      reinterpret_cast<const char *>(arg1));
    }

    /**
     * renameat(olddirfd, oldpath, newdirfd, newpath).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t renameAt(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::renameAt(
            static_cast<int>(arg0), reinterpret_cast<const char *>(arg1), static_cast<int>(arg2),
            reinterpret_cast<const char *>(arg3));
    }

    /**
     * renameat2(olddirfd, oldpath, newdirfd, newpath, flags).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t renameAt2(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::renameAt2(
            static_cast<int>(arg0), reinterpret_cast<const char *>(arg1), static_cast<int>(arg2),
            reinterpret_cast<const char *>(arg3), static_cast<unsigned int>(arg4));
    }

    /**
     * lseek(fd, offset, whence).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t lseek(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioSeek::lseek(static_cast<int>(arg0), static_cast<off64_t>(arg1),
                                static_cast<int>(arg2), capio_tid());
    }

    /**
     * creat(pathname, mode).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t creat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioOpen::creat(std::string_view(reinterpret_cast<const char *>(arg0)),
                                static_cast<mode_t>(arg1), capio_tid());
    }

    /**
     * open(pathname, flags, mode).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t open(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioOpen::open(std::string_view(reinterpret_cast<const char *>(arg0)),
                               static_cast<int>(arg1), static_cast<mode_t>(arg2), capio_tid());
    }

    /**
     * openat(dirfd, pathname, flags, mode).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t openAt(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioOpen::openAt(static_cast<int>(arg0),
                                 std::string_view(reinterpret_cast<const char *>(arg1)),
                                 static_cast<int>(arg2), static_cast<mode_t>(arg3), capio_tid());
    }

    /**
     * read(fd, buffer, count).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t read(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioRead::read(static_cast<int>(arg0), reinterpret_cast<void *>(arg1),
                               static_cast<off64_t>(arg2), capio_tid());
    }

    /**
     * readv(fd, iov, iovcnt).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t readv(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioRead::readv(static_cast<int>(arg0),
                                reinterpret_cast<const struct iovec *>(arg1),
                                static_cast<int>(arg2), capio_tid());
    }

    /**
     * pread64(fd, buffer, count, offset).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t pread(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioRead::pread(static_cast<int>(arg0), static_cast<off64_t>(arg2),
                                static_cast<off64_t>(arg3), capio_tid());
    }

    /**
     * preadv(fd, iov, iovcnt, offset) and preadv2, which takes -1 for the file offset.
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t preadv(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioRead::preadv(static_cast<int>(arg0),
                                 reinterpret_cast<const struct iovec *>(arg1),
                                 static_cast<int>(arg2), static_cast<off64_t>(arg3), capio_tid());
    }

    /**
     * write(fd, buffer, count).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t write(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioWrite::write(static_cast<int>(arg0), reinterpret_cast<const void *>(arg1),
                                 static_cast<off64_t>(arg2), capio_tid());
    }

    /**
     * writev(fd, iov, iovcnt).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t writev(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioWrite::writev(static_cast<int>(arg0),
                                  reinterpret_cast<const struct iovec *>(arg1),
                                  static_cast<int>(arg2), capio_tid());
    }

    /**
     * stat(pathname, statbuf).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t stat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::stat(reinterpret_cast<const char *>(arg0),
                               reinterpret_cast<struct stat *>(arg1), capio_tid());
    }

    /**
     * lstat(pathname, statbuf).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t lstat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::lstat(reinterpret_cast<const char *>(arg0),
                                reinterpret_cast<struct stat *>(arg1), capio_tid());
    }

    /**
     * fstat(fd, statbuf).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t fstat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::fstat(static_cast<int>(arg0), reinterpret_cast<struct stat *>(arg1),
                                capio_tid());
    }

    /**
     * newfstatat(dirfd, pathname, statbuf, flags).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t fstatat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::fstatat(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                  reinterpret_cast<struct stat *>(arg2), static_cast<int>(arg3),
                                  capio_tid());
    }

    /**
     * statx(dirfd, pathname, flags, mask, statxbuf).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t statx(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::statx(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                static_cast<int>(arg2), static_cast<int>(arg3),
                                reinterpret_cast<struct statx *>(arg4), capio_tid());
    }

    /**
     * fstatfs(fd, buf).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t fstatfs(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::fstatfs(static_cast<int>(arg0), reinterpret_cast<struct statfs *>(arg1),
                                  capio_tid());
    }

    /**
     * getxattr(pathname, name, value, size).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t getxattr(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::getxattr(reinterpret_cast<const char *>(arg0), capio_tid());
    }

    /**
     * lgetxattr(pathname, name, value, size).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t lgetxattr(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::lgetxattr(reinterpret_cast<const char *>(arg0), capio_tid());
    }

    /**
     * fgetxattr(fd, name, value, size).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t fgetxattr(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::fgetxattr(static_cast<int>(arg0),
                                        reinterpret_cast<const char *>(arg1), capio_tid());
    }

    /**
     * flistxattr(fd, list, size).
     *
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t flistxattr(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::flistxattr(static_cast<int>(arg0), capio_tid());
    }

    /**
     * @return the table of the hook: at the number of each system call, the member that handles it
     */
    static constexpr std::array<CPHandler_t, nrSyscalls> buildSyscallTable() {
        std::array<CPHandler_t, nrSyscalls> table{0};

        for (auto &entry : table) {
            entry = notHandled;
        }

#ifdef SYS_access
        table[SYS_access] = access;
#endif
#ifdef SYS_chdir
        table[SYS_chdir] = chdir;
#endif
#ifdef SYS_fchdir
        table[SYS_fchdir] = fchdir;
#endif
#ifdef SYS_chmod
        table[SYS_chmod] = chmod;
#endif
#ifdef SYS_fchmod
        table[SYS_fchmod] = fchmod;
#endif
#ifdef SYS_fchmodat
        table[SYS_fchmodat] = fchmodat;
#endif
#ifdef SYS_chown
        table[SYS_chown] = chown;
#endif
#ifdef SYS_fchown
        table[SYS_fchown] = fchown;
#endif
#ifdef SYS_fchownat
        table[SYS_fchownat] = fchownat;
#endif
#ifdef SYS_close
        table[SYS_close] = close;
#endif
#ifdef SYS_close_range
        table[SYS_close_range] = closeRange;
#endif
#ifdef SYS_copy_file_range
        table[SYS_copy_file_range] = copyFileRange;
#endif
#ifdef SYS_creat
        table[SYS_creat] = creat;
#endif
#ifdef SYS_dup
        table[SYS_dup] = dup;
#endif
#ifdef SYS_dup2
        table[SYS_dup2] = dup2;
#endif
#ifdef SYS_dup3
        table[SYS_dup3] = dup3;
#endif
#ifdef SYS_execve
        table[SYS_execve] = execve;
#endif
#ifdef SYS_exit
        table[SYS_exit] = exit;
#endif
#ifdef SYS_exit_group
        table[SYS_exit_group] = exitGroup;
#endif
#ifdef SYS_faccessat
        table[SYS_faccessat] = faccessat;
#endif
#ifdef SYS_faccessat2
        table[SYS_faccessat2] = faccessat;
#endif
#ifdef SYS_fcntl
        table[SYS_fcntl] = fcntl;
#endif
#ifdef SYS_fgetxattr
        table[SYS_fgetxattr] = fgetxattr;
#endif
#ifdef SYS_flistxattr
        table[SYS_flistxattr] = flistxattr;
#endif
#ifdef SYS_fork
        table[SYS_fork] = fork;
#endif
#ifdef SYS_fstat
        table[SYS_fstat] = fstat;
#endif
#ifdef SYS_fstatfs
        table[SYS_fstatfs] = fstatfs;
#endif
#ifdef SYS_getcwd
        table[SYS_getcwd] = getcwd;
#endif
#ifdef SYS_getdents
        table[SYS_getdents] = getdents;
#endif
#ifdef SYS_getdents64
        table[SYS_getdents64] = getdents64;
#endif
#ifdef SYS_getxattr
        table[SYS_getxattr] = getxattr;
#endif
#ifdef SYS_ioctl
        table[SYS_ioctl] = ioctl;
#endif
#ifdef SYS_lgetxattr
        table[SYS_lgetxattr] = lgetxattr;
#endif
#ifdef SYS_lseek
        table[SYS_lseek] = lseek;
#endif
#ifdef SYS_lstat
        table[SYS_lstat] = lstat;
#endif
#ifdef SYS_mkdir
        table[SYS_mkdir] = mkdir;
#endif
#ifdef SYS_mkdirat
        table[SYS_mkdirat] = mkdirAt;
#endif
#ifdef SYS_newfstatat
        table[SYS_newfstatat] = fstatat;
#endif
#ifdef SYS_open
        table[SYS_open] = open;
#endif
#ifdef SYS_openat
        table[SYS_openat] = openAt;
#endif
#ifdef SYS_pread64
        table[SYS_pread64] = pread;
#endif
#ifdef SYS_preadv
        table[SYS_preadv] = preadv;
#endif
#ifdef SYS_preadv2
        table[SYS_preadv2] = preadv;
#endif
#ifdef SYS_read
        table[SYS_read] = read;
#endif
#ifdef SYS_readv
        table[SYS_readv] = readv;
#endif
#ifdef SYS_rename
        table[SYS_rename] = rename;
#endif
#ifdef SYS_renameat
        table[SYS_renameat] = renameAt;
#endif
#ifdef SYS_renameat2
        table[SYS_renameat2] = renameAt2;
#endif
#ifdef SYS_rmdir
        table[SYS_rmdir] = rmdir;
#endif
#ifdef SYS_sendfile
        table[SYS_sendfile] = sendfile;
#endif
#ifdef SYS_splice
        table[SYS_splice] = splice;
#endif
#ifdef SYS_stat
        table[SYS_stat] = stat;
#endif
#ifdef SYS_statx
        table[SYS_statx] = statx;
#endif
#ifdef SYS_sync_file_range
        table[SYS_sync_file_range] = syncFileRange;
#endif
#ifdef SYS_sync_file_range2
        table[SYS_sync_file_range2] = syncFileRange;
#endif
#ifdef SYS_umask
        table[SYS_umask] = umask;
#endif
#ifdef SYS_unlink
        table[SYS_unlink] = unlink;
#endif
#ifdef SYS_unlinkat
        table[SYS_unlinkat] = unlinkAt;
#endif
#ifdef SYS_write
        table[SYS_write] = write;
#endif
#ifdef SYS_writev
        table[SYS_writev] = writev;
#endif

        return table;
    }
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_SYSCALL_ADAPTER_HPP
