#ifndef CAPIO_POSIX_HANDLERS_SYSCALL_ADAPTER_HPP
#define CAPIO_POSIX_HANDLERS_SYSCALL_ADAPTER_HPP

#include <algorithm>
#include <array>

#include "utils/types.hpp"
#include <sys/syscall.h>

/**
 * The upper level of the handlers: it adapts a system call to the handler classes. It takes the
 * six raw arguments of the call, extracts the ones the call uses, casts them to their types, and
 * runs the handler that does the work. It also builds the table that the hook uses to find the
 * adapter of a system call.
 */

class SyscallAdapter {
  public:
    static constexpr long NR_SYSCALLS = 1 + std::max({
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
     * Handler for syscall not handled and interrupt syscall_intercept
     */
    static CPResult_t not_handled_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5);

    // ---- the adapters, one for each system call ----

#if defined(SYS_close)

    static CPResult_t close_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);
#endif // SYS_close
#if defined(SYS_close_range)

    static CPResult_t close_range_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                          long arg5);
#endif // SYS_close_range
#if defined(SYS_dup) || defined(SYS_dup2) || defined(SYS_dup3)

    static CPResult_t dup_handler(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5);
#ifdef SYS_dup2
    static CPResult_t dup2_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5);
#endif

    static CPResult_t dup3_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5);
#endif // SYS_dup || SYS_dup2 || SYS_dup3
#if defined(SYS_fcntl)

    static CPResult_t fcntl_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);
#endif // SYS_fcntl
#if defined(SYS_creat) || defined(SYS_open) || defined(SYS_openat)

    static CPResult_t creat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);

    static CPResult_t open_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5);

    static CPResult_t openat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5);
#endif // SYS_creat || SYS_open || SYS_openat
#if defined(SYS_read) || defined(SYS_readv)

    static CPResult_t read_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5);

    static CPResult_t readv_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);
#ifdef SYS_pread64
    static CPResult_t pread_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);
#endif
#if defined(SYS_preadv) || defined(SYS_preadv2)
    static CPResult_t preadv_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5);
#endif
#endif // SYS_read || SYS_readv
#if defined(SYS_write) || defined(SYS_writev)

    static CPResult_t write_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);

    static CPResult_t writev_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5);
#endif // SYS_write || SYS_writev
#if defined(SYS_lseek)

    static CPResult_t lseek_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);
#endif // SYS_lseek
#if defined(SYS_copy_file_range)

    static CPResult_t copy_file_range_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                              long arg5);
#endif // SYS_copy_file_range
#if defined(SYS_splice) || defined(SYS_sendfile)
#ifdef SYS_splice
    static CPResult_t splice_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5);
#endif
#ifdef SYS_sendfile
    static CPResult_t sendfile_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                       long arg5);
#endif
#endif // SYS_splice || SYS_sendfile
#if defined(SYS_fstat) || defined(SYS_lstat) || defined(SYS_newfstatat) || defined(SYS_stat)

    static CPResult_t fstat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);

    static CPResult_t fstatat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                      long arg5);

    static CPResult_t lstat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);

    static CPResult_t stat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5);
#endif // SYS_fstat || SYS_lstat || SYS_newfstatat || SYS_stat
#if defined(SYS_statx)

    static CPResult_t statx_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);
#endif // SYS_statx
#if defined(SYS_fstatfs)

    static CPResult_t fstatfs_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                      long arg5);
#endif // SYS_fstatfs
#if defined(SYS_access) || defined(SYS_faccessat) || defined(SYS_faccessat2)

    static CPResult_t access_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5);

    static CPResult_t faccessat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                        long arg5);
#endif // SYS_access || SYS_faccessat || SYS_faccessat2

    static CPResult_t fchmod_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5);

    static CPResult_t chmod_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);

    static CPResult_t fchmodat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                       long arg5);

    static CPResult_t fchown_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5);

    static CPResult_t chown_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);

    static CPResult_t fchownat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                       long arg5);
#if defined(SYS_getxattr)
    static CPResult_t getxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                       long arg5);
#endif
#if defined(SYS_lgetxattr)
    static CPResult_t lgetxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                        long arg5);
#endif
#if defined(SYS_flistxattr)
    static CPResult_t flistxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5);
#endif
#if defined(SYS_fgetxattr)
    static CPResult_t fgetxattr_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                        long arg5);
#endif

#if defined(SYS_mkdir) || defined(SYS_mkdirat) || defined(SYS_rmdir)

    static CPResult_t mkdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);

    static CPResult_t mkdirat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                      long arg5);

    static CPResult_t rmdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);
#endif // SYS_mkdir || SYS_mkdirat || SYS_rmdir
#if defined(SYS_unlink) || defined(SYS_unlinkat)

    static CPResult_t unlink_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5);

    static CPResult_t unlinkat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                       long arg5);
#endif // SYS_unlink || SYS_unlinkat

    static CPResult_t renameat2_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                        long arg5);

    static CPResult_t rename_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5);

    static CPResult_t renameat_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                       long arg5);
#if defined(SYS_getdents) || defined(SYS_getdents64)

    /// getdents reads a CAPIO directory as read reads a file, through capio_cached_read
    static CPResult_t getdents_handler_impl(long arg0, long arg1, long arg2, bool is64bit);

    static CPResult_t getdents_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                       long arg5);

    static CPResult_t getdents64_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5);
#endif // SYS_getdents || SYS_getdents64
#if defined(SYS_chdir)

    /*
     * chdir could be done to a CAPIO dir that is not present in the filesystem.
     * For this reason if chdir is done to a CAPIO directory we don't give control
     * to the kernel.
     */

    static CPResult_t chdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);
#endif // SYS_chdir
#if defined(SYS_fchdir)

    static CPResult_t fchdir_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5);
#endif // SYS_fchdir
#if defined(SYS_getcwd)

    static CPResult_t getcwd_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5);
#endif // SYS_getcwd
#if defined(SYS_fork)

    static CPResult_t fork_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5);
#endif // SYS_fork
#if defined(SYS_execve)

    static CPResult_t execve_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                     long arg5);
#endif // SYS_execve
#if defined(SYS_exit) || defined(SYS_exit_group)

    static CPResult_t exit_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5);

    static CPResult_t exit_group_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                         long arg5);
#endif // SYS_exit || SYS_exit_group
#if defined(SYS_umask)

    static CPResult_t umask_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);
#endif // SYS_umask
#if defined(SYS_ioctl)

    static CPResult_t ioctl_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5);
#endif // SYS_ioctl
#if defined(SYS_sync_file_range) || defined(SYS_sync_file_range2)

    /**
     * sync_file_range and sync_file_range2, which only differ in the order of their arguments after
     * the descriptor. The memory variant does not implement them: its descriptors are of /dev/null,
     * and the kernel would sync nothing. The FS variant lets the kernel run them, as its
     * descriptors are real.
     */
    static CPResult_t sync_file_range_handler(long arg0, long arg1, long arg2, long arg3, long arg4,
                                              long arg5);
#endif // SYS_sync_file_range || SYS_sync_file_range2

    static constexpr std::array<CPHandler_t, NR_SYSCALLS> build_table() {
        std::array<CPHandler_t, NR_SYSCALLS> _syscallTable{0};

        for (int i = 0; i < NR_SYSCALLS; i++) {
            _syscallTable[i] = not_handled_handler;
        }

#ifdef SYS_access
        _syscallTable[SYS_access] = access_handler;
#endif
#ifdef SYS_chdir
        _syscallTable[SYS_chdir] = chdir_handler;
#endif
#ifdef SYS_fchdir
        _syscallTable[SYS_fchdir] = fchdir_handler;
#endif
#ifdef SYS_chmod
        _syscallTable[SYS_chmod] = chmod_handler;
#endif
#ifdef SYS_fchmod
        _syscallTable[SYS_fchmod] = fchmod_handler;
#endif
#ifdef SYS_fchmodat
        _syscallTable[SYS_fchmodat] = fchmodat_handler;
#endif
#ifdef SYS_chown
        _syscallTable[SYS_chown] = chown_handler;
#endif
#ifdef SYS_fchown
        _syscallTable[SYS_fchown] = fchown_handler;
#endif
#ifdef SYS_fchownat
        _syscallTable[SYS_fchownat] = fchownat_handler;
#endif
#ifdef SYS_close
        _syscallTable[SYS_close] = close_handler;
#endif
#ifdef SYS_close_range
        _syscallTable[SYS_close_range] = close_range_handler;
#endif
#ifdef SYS_copy_file_range
        _syscallTable[SYS_copy_file_range] = copy_file_range_handler;
#endif
#ifdef SYS_creat
        _syscallTable[SYS_creat] = creat_handler;
#endif
#ifdef SYS_dup
        _syscallTable[SYS_dup] = dup_handler;
#endif
#ifdef SYS_dup2
        _syscallTable[SYS_dup2] = dup2_handler;
#endif
#ifdef SYS_dup3
        _syscallTable[SYS_dup3] = dup3_handler;
#endif
#ifdef SYS_execve
        _syscallTable[SYS_execve] = execve_handler;
#endif
#ifdef SYS_exit
        _syscallTable[SYS_exit] = exit_handler;
#endif
#ifdef SYS_exit_group
        _syscallTable[SYS_exit_group] = exit_group_handler;
#endif
#ifdef SYS_faccessat
        _syscallTable[SYS_faccessat] = faccessat_handler;
#endif
#ifdef SYS_faccessat2
        _syscallTable[SYS_faccessat2] = faccessat_handler;
#endif
#ifdef SYS_fcntl
        _syscallTable[SYS_fcntl] = fcntl_handler;
#endif
#ifdef SYS_fgetxattr
        _syscallTable[SYS_fgetxattr] = fgetxattr_handler;
#endif
#ifdef SYS_flistxattr
        _syscallTable[SYS_flistxattr] = flistxattr_handler;
#endif
#ifdef SYS_fork
        _syscallTable[SYS_fork] = fork_handler;
#endif
#ifdef SYS_fstat
        _syscallTable[SYS_fstat] = fstat_handler;
#endif
#ifdef SYS_fstatfs
        _syscallTable[SYS_fstatfs] = fstatfs_handler;
#endif
#ifdef SYS_getcwd
        _syscallTable[SYS_getcwd] = getcwd_handler;
#endif
#ifdef SYS_getdents
        _syscallTable[SYS_getdents] = getdents_handler;
#endif
#ifdef SYS_getdents64
        _syscallTable[SYS_getdents64] = getdents64_handler;
#endif
#ifdef SYS_getxattr
        _syscallTable[SYS_getxattr] = getxattr_handler;
#endif
#ifdef SYS_ioctl
        _syscallTable[SYS_ioctl] = ioctl_handler;
#endif
#ifdef SYS_lgetxattr
        _syscallTable[SYS_lgetxattr] = lgetxattr_handler;
#endif
#ifdef SYS_lseek
        _syscallTable[SYS_lseek] = lseek_handler;
#endif
#ifdef SYS_lstat
        _syscallTable[SYS_lstat] = lstat_handler;
#endif
#ifdef SYS_mkdir
        _syscallTable[SYS_mkdir] = mkdir_handler;
#endif
#ifdef SYS_mkdirat
        _syscallTable[SYS_mkdirat] = mkdirat_handler;
#endif
#ifdef SYS_newfstatat
        _syscallTable[SYS_newfstatat] = fstatat_handler;
#endif
#ifdef SYS_open
        _syscallTable[SYS_open] = open_handler;
#endif
#ifdef SYS_openat
        _syscallTable[SYS_openat] = openat_handler;
#endif
#ifdef SYS_pread64
        _syscallTable[SYS_pread64] = pread_handler;
#endif
#ifdef SYS_preadv
        _syscallTable[SYS_preadv] = preadv_handler;
#endif
#ifdef SYS_preadv2
        _syscallTable[SYS_preadv2] = preadv_handler;
#endif
#ifdef SYS_read
        _syscallTable[SYS_read] = read_handler;
#endif
#ifdef SYS_readv
        _syscallTable[SYS_readv] = readv_handler;
#endif
#ifdef SYS_rename
        _syscallTable[SYS_rename] = rename_handler;
#endif
#ifdef SYS_renameat
        _syscallTable[SYS_renameat] = renameat_handler;
#endif
#ifdef SYS_renameat2
        _syscallTable[SYS_renameat2] = renameat2_handler;
#endif
#ifdef SYS_rmdir
        _syscallTable[SYS_rmdir] = rmdir_handler;
#endif
#ifdef SYS_sendfile
        _syscallTable[SYS_sendfile] = sendfile_handler;
#endif
#ifdef SYS_splice
        _syscallTable[SYS_splice] = splice_handler;
#endif
#ifdef SYS_stat
        _syscallTable[SYS_stat] = stat_handler;
#endif
#ifdef SYS_statx
        _syscallTable[SYS_statx] = statx_handler;
#endif
#ifdef SYS_sync_file_range
        _syscallTable[SYS_sync_file_range] = sync_file_range_handler;
#endif
#ifdef SYS_sync_file_range2
        _syscallTable[SYS_sync_file_range2] = sync_file_range_handler;
#endif
#ifdef SYS_umask
        _syscallTable[SYS_umask] = umask_handler;
#endif
#ifdef SYS_unlink
        _syscallTable[SYS_unlink] = unlink_handler;
#endif
#ifdef SYS_unlinkat
        _syscallTable[SYS_unlinkat] = unlinkat_handler;
#endif
#ifdef SYS_write
        _syscallTable[SYS_write] = write_handler;
#endif
#ifdef SYS_writev
        _syscallTable[SYS_writev] = writev_handler;
#endif

        return _syscallTable;
    }
};

#endif
