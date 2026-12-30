/**
 * @file capio_syscall_adapter.hpp
 * @brief Raw-argument adapter and dispatch table between Interceptor and Capio* syscall handlers.
 */

#ifndef CAPIO_POSIX_SYSCALL_CAPIO_SYSCALL_ADAPTER_HPP
#define CAPIO_POSIX_SYSCALL_CAPIO_SYSCALL_ADAPTER_HPP

#include <array>
#include <string_view>

#include <linux/sched.h>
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
#include "handlers/capio_uring.hpp"
#include "handlers/capio_write.hpp"

#include "utils/thread_context.hpp"
#include "utils/types.hpp"

/**
 * @brief Adapter layer between Interceptor::hook and the typed Capio* syscall handler classes.
 *
 * Each syscall adapter member conforms to CPHandler_t: it receives the six raw register-width
 * arguments passed to the kernel, casts the relevant arguments to their POSIX types, and forwards
 * the call to the corresponding Capio* handler (which interacts with ClientRequests,
 * FileDescriptorTable, and Kernel in either the memory or FS variant).
 *
 * Every adapter returns a CPResult_t: the syscall return value, a negated errno on failure, or
 * CAPIO_TO_KERNEL when CAPIO does not handle the call and the kernel must execute it. All adapter
 * methods are declared on every architecture, while buildSyscallTable() guards table registration
 * with `#ifdef SYS_*` for the syscalls available in the target kernel headers.
 */
class CapioSyscallAdapter {
    /**
     * @brief Default table entry for system calls not intercepted by CAPIO.
     *
     * @param arg0 Unused.
     * @param arg1 Unused.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Always CAPIO_TO_KERNEL.
     */
    static CPResult_t notHandled(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CAPIO_TO_KERNEL;
    }

  public:
    /**
     * @brief Check whether a syscall table entry delegates unconditionally to the kernel.
     *
     * @param handler Function pointer retrieved from the syscall dispatch table.
     * @return True if @p handler is notHandled(), false if CAPIO intercepts the syscall.
     */
    static constexpr bool isNotHandled(const CPHandler_t handler) { return handler == notHandled; }

    /**
     * @brief Number of entries in the syscall dispatch table.
     *
     * Equals one past the largest syscall number in the target kernel headers, computed by CMake
     * as CAPIO_SYSCALL_TABLE_SIZE.
     */
    static constexpr long tableSize = CAPIO_SYSCALL_TABLE_SIZE;

    /**
     * @brief Adapter for access(pathname, mode), forwarding to CapioStat::access().
     *
     * @param arg0 Pointer to the NUL-terminated path (`const char *`).
     * @param arg1 Accessibility mode flags (`mode_t`).
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The syscall result, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t access(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::access(reinterpret_cast<const char *>(arg0), static_cast<mode_t>(arg1));
    }

    /**
     * @brief Adapter for faccessat(dirfd, pathname, mode) and faccessat2(dirfd, pathname, mode,
     * flags), forwarding to CapioStat::faccessat().
     *
     * @param arg0 Base directory descriptor or AT_FDCWD (`int`).
     * @param arg1 Pointer to the NUL-terminated path (`const char *`).
     * @param arg2 Accessibility mode flags (`mode_t`).
     * @param arg3 Flags for faccessat2 (`int`), ignored for faccessat.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The syscall result, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t faccessat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::faccessat(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                    static_cast<mode_t>(arg2), static_cast<int>(arg3));
    }

    /**
     * @brief Adapter for chdir(pathname), forwarding to CapioDirectory::chdir().
     *
     * @param arg0 Pointer to the NUL-terminated directory path (`const char *`).
     * @param arg1 Unused.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The syscall result, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t chdir(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::chdir(std::string_view(reinterpret_cast<const char *>(arg0)));
    }

    /**
     * @brief Adapter for fchdir(fd), forwarding to CapioDirectory::fchdir().
     *
     * @param arg0 Directory file descriptor (`int`).
     * @param arg1 Unused.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The syscall result, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t fchdir(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::fchdir(static_cast<int>(arg0));
    }

    /**
     * @brief Adapter for chmod(pathname, mode), forwarding to CapioMetadata::chmod().
     *
     * @param arg0 Pointer to the NUL-terminated path (`const char *`).
     * @param arg1 New permission bits (`mode_t`).
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The syscall result, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t chmod(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::chmod(reinterpret_cast<const char *>(arg0),
                                    static_cast<mode_t>(arg1));
    }

    /**
     * @brief Adapter for fchmod(fd, mode), forwarding to CapioMetadata::fchmod().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 New permission bits (`mode_t`).
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The syscall result, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t fchmod(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::fchmod(static_cast<int>(arg0), static_cast<mode_t>(arg1));
    }

    /**
     * @brief Adapter for fchmodat(dirfd, pathname, mode), forwarding to CapioMetadata::fchmodat().
     *
     * @param arg0 Base directory descriptor or AT_FDCWD (`int`).
     * @param arg1 Pointer to the NUL-terminated path (`const char *`).
     * @param arg2 New permission bits (`mode_t`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The syscall result, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t fchmodat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::fchmodat(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                       static_cast<mode_t>(arg2));
    }

    /**
     * @brief Adapter for chown(pathname, owner, group), forwarding to CapioMetadata::chown().
     *
     * @param arg0 Pointer to the NUL-terminated path (`const char *`).
     * @param arg1 New owner user ID (`uid_t`).
     * @param arg2 New owner group ID (`gid_t`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The syscall result, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t chown(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::chown(reinterpret_cast<const char *>(arg0), static_cast<uid_t>(arg1),
                                    static_cast<gid_t>(arg2));
    }

    /**
     * @brief Adapter for fchown(fd, owner, group), forwarding to CapioMetadata::fchown().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 New owner user ID (`uid_t`).
     * @param arg2 New owner group ID (`gid_t`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The syscall result, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t fchown(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::fchown(static_cast<int>(arg0), static_cast<uid_t>(arg1),
                                     static_cast<gid_t>(arg2));
    }

    /**
     * @brief Adapter for fchownat(dirfd, pathname, owner, group, flags), forwarding to
     * CapioMetadata::fchownat().
     *
     * @param arg0 Base directory descriptor or AT_FDCWD (`int`).
     * @param arg1 Pointer to the NUL-terminated path (`const char *`).
     * @param arg2 New owner user ID (`uid_t`).
     * @param arg3 New owner group ID (`gid_t`).
     * @param arg4 Call flags (`int`).
     * @param arg5 Unused.
     * @return The syscall result, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t fchownat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::fchownat(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                       static_cast<uid_t>(arg2), static_cast<gid_t>(arg3),
                                       static_cast<int>(arg4));
    }

    /**
     * @brief Adapter for close(fd), forwarding to CapioClose::close().
     *
     * @param arg0 File descriptor to close (`int`).
     * @param arg1 Unused.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The syscall result, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t close(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioClose::close(static_cast<int>(arg0));
    }

    /**
     * @brief Adapter for close_range(first, last, flags), forwarding to CapioClose::closeRange().
     *
     * @param arg0 First descriptor in the range (`unsigned`).
     * @param arg1 Last descriptor in the range (`unsigned`).
     * @param arg2 close_range flags (`unsigned`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The syscall result, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t closeRange(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioClose::closeRange(static_cast<unsigned>(arg0), static_cast<unsigned>(arg1),
                                      static_cast<unsigned>(arg2));
    }

    /**
     * @brief Adapter for copy_file_range(fd_in, off_in, fd_out, off_out, len, flags), forwarding
     * to CapioCopy::copyFileRange().
     *
     * @param arg0 Source file descriptor (`int`).
     * @param arg1 Optional pointer to source offset (`loff_t *`).
     * @param arg2 Destination file descriptor (`int`).
     * @param arg3 Optional pointer to destination offset (`loff_t *`).
     * @param arg4 Maximum number of bytes to copy (`size_t`).
     * @param arg5 Copy flags (`unsigned int`).
     * @return Bytes copied, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t copyFileRange(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5) {
        return CapioCopy::copyFileRange(static_cast<int>(arg0), reinterpret_cast<loff_t *>(arg1),
                                        static_cast<int>(arg2), reinterpret_cast<loff_t *>(arg3),
                                        static_cast<size_t>(arg4), static_cast<unsigned int>(arg5));
    }

    /**
     * @brief Adapter for splice(fd_in, off_in, fd_out, off_out, len, flags), forwarding to
     * CapioCopy::splice().
     *
     * @param arg0 Source file descriptor (`int`).
     * @param arg1 Optional pointer to source offset (`const loff_t *`).
     * @param arg2 Destination file descriptor (`int`).
     * @param arg3 Destination offset pointer (unused by CapioCopy::splice()).
     * @param arg4 Maximum number of bytes to copy (`size_t`).
     * @param arg5 Splice flags (unused by CapioCopy::splice()).
     * @return -EINVAL for CAPIO files in the memory variant, or CAPIO_TO_KERNEL.
     */
    static CPResult_t splice(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioCopy::splice(static_cast<int>(arg0), reinterpret_cast<const loff_t *>(arg1),
                                 static_cast<int>(arg2), static_cast<size_t>(arg4));
    }

    /**
     * @brief Adapter for sendfile(out_fd, in_fd, offset, count), forwarding to
     * CapioCopy::sendfile().
     *
     * @param arg0 Destination file descriptor (`int`).
     * @param arg1 Source file descriptor (`int`).
     * @param arg2 Optional pointer to source offset (`const loff_t *`).
     * @param arg3 Maximum number of bytes to copy (`size_t`).
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return -EINVAL for CAPIO files in the memory variant, or CAPIO_TO_KERNEL.
     */
    static CPResult_t sendfile(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioCopy::sendfile(static_cast<int>(arg0), static_cast<int>(arg1),
                                   reinterpret_cast<const loff_t *>(arg2),
                                   static_cast<size_t>(arg3));
    }

    /**
     * @brief Adapter for dup(oldfd), forwarding to CapioDescriptor::dup().
     *
     * @param arg0 File descriptor to duplicate (`int`).
     * @param arg1 Unused.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The new file descriptor, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t dup(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDescriptor::dup(static_cast<int>(arg0));
    }

    /**
     * @brief Adapter for dup2(oldfd, newfd), forwarding to CapioDescriptor::dupOnto().
     *
     * @param arg0 Source file descriptor (`int`).
     * @param arg1 Target file descriptor (`int`).
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The target descriptor, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t dup2(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDescriptor::dupOnto(static_cast<int>(arg0), static_cast<int>(arg1), 0, false);
    }

    /**
     * @brief Adapter for dup3(oldfd, newfd, flags), forwarding to CapioDescriptor::dupOnto().
     *
     * @param arg0 Source file descriptor (`int`).
     * @param arg1 Target file descriptor (`int`).
     * @param arg2 Duplication flags such as O_CLOEXEC (`int`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The target descriptor, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t dup3(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDescriptor::dupOnto(static_cast<int>(arg0), static_cast<int>(arg1),
                                        static_cast<int>(arg2), true);
    }

    /**
     * @brief Adapter for fcntl(fd, cmd, arg), forwarding to CapioDescriptor::fcntl().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 Control command (`int`).
     * @param arg2 Command-specific integer or pointer argument (`long`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The command result, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t fcntl(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDescriptor::fcntl(static_cast<int>(arg0), static_cast<int>(arg1), arg2);
    }

    /**
     * @brief Adapter for execve(pathname, argv, envp), forwarding to CapioProcess::execve().
     *
     * @param arg0 Unused (program path).
     * @param arg1 Unused (argument vector).
     * @param arg2 Unused (environment vector).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Always CAPIO_TO_KERNEL.
     */
    static CPResult_t execve(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::execve();
    }

    /**
     * @brief Adapter for exit(status), forwarding to CapioProcess::exit().
     *
     * @param arg0 Unused (exit status).
     * @param arg1 Unused.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Always CAPIO_TO_KERNEL.
     */
    static CPResult_t exit(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::exit();
    }

    /**
     * @brief Adapter for exit_group(status), forwarding to CapioProcess::exitGroup().
     *
     * @param arg0 Unused (exit status).
     * @param arg1 Unused.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Always CAPIO_TO_KERNEL.
     */
    static CPResult_t exitGroup(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::exitGroup();
    }

    /**
     * @brief Adapter for fork(), forwarding to CapioProcess::fork().
     *
     * @param arg0 Unused.
     * @param arg1 Unused.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The child PID / 0, a negated errno, or CAPIO_TO_KERNEL if SYS_fork is unavailable.
     */
    static CPResult_t fork(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::fork();
    }

    /**
     * @brief Adapter for clone(flags, stack, parent_tid, child_tid, tls), forwarding to
     * CapioProcess::clone().
     *
     * @param arg0 Clone flags (`unsigned long`).
     * @param arg1 Unused (child stack pointer).
     * @param arg2 Unused (parent TID pointer).
     * @param arg3 Unused (child TID pointer).
     * @param arg4 Unused (TLS descriptor).
     * @param arg5 Unused.
     * @return Always CAPIO_TO_KERNEL.
     */
    static CPResult_t clone(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::clone(static_cast<unsigned long>(arg0));
    }

    /**
     * @brief Adapter for clone3(args, size), forwarding `args->flags` to CapioProcess::clone().
     *
     * @param arg0 Pointer to `const struct clone_args`.
     * @param arg1 Unused (size of `struct clone_args`).
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Always CAPIO_TO_KERNEL.
     */
    static CPResult_t clone3(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        const auto *args = reinterpret_cast<const struct clone_args *>(arg0);
        return args != nullptr ? CapioProcess::clone(args->flags) : CAPIO_TO_KERNEL;
    }

    /**
     * @brief Adapter for vfork(), forwarding CLONE_VM to CapioProcess::clone().
     *
     * @param arg0 Unused.
     * @param arg1 Unused.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Always CAPIO_TO_KERNEL.
     */
    static CPResult_t vfork(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::clone(CLONE_VM);
    }

    /**
     * @brief Adapter for ioctl(fd, request, arg), forwarding to CapioProcess::ioctl().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 ioctl request code (`unsigned long`).
     * @param arg2 Request-specific argument (`long`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return -ENOTTY for CAPIO files in the memory variant, or CAPIO_TO_KERNEL.
     */
    static CPResult_t ioctl(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::ioctl(static_cast<int>(arg0), static_cast<unsigned long>(arg1), arg2);
    }

#ifdef CAPIO_HAS_IO_URING
    /**
     * @brief Adapter for io_uring_setup(entries, params), forwarding to
     * CapioUring::ioUringSetup().
     *
     * @param arg0 Requested number of SQ entries (`unsigned`).
     * @param arg1 Pointer to `io_uring_params`.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The ring descriptor, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t ioUringSetup(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5) {
        return CapioUring::ioUringSetup(static_cast<unsigned>(arg0),
                                        reinterpret_cast<io_uring_params *>(arg1));
    }

    /**
     * @brief Adapter for io_uring_enter(fd, to_submit, min_complete, flags, arg, argsz),
     * forwarding to CapioUring::ioUringEnter().
     *
     * @param arg0 Ring file descriptor (`int`).
     * @param arg1 Number of SQEs to submit (`unsigned`).
     * @param arg2 Minimum number of CQEs to wait for (`unsigned`).
     * @param arg3 IORING_ENTER_* flags (`unsigned`).
     * @param arg4 Signal mask or `io_uring_getevents_arg` pointer (`long`).
     * @param arg5 Size of @p arg4 in bytes (`long`).
     * @return Number of submitted SQEs, a negated errno, or CAPIO_TO_KERNEL.
     * @throws CapioUnimplementedException Propagated from CapioUring::ioUringEnter() for
     * unsupported CAPIO SQEs.
     */
    static CPResult_t ioUringEnter(long arg0, long arg1, long arg2, long arg3, long arg4,
                                   long arg5) {
        return CapioUring::ioUringEnter(static_cast<int>(arg0), static_cast<unsigned>(arg1),
                                        static_cast<unsigned>(arg2), static_cast<unsigned>(arg3),
                                        arg4, arg5);
    }

    /**
     * @brief Adapter for io_uring_register(fd, opcode, arg, nr_args), forwarding to
     * CapioUring::ioUringRegister().
     *
     * @param arg0 Ring file descriptor (`int`).
     * @param arg1 Registration opcode (`unsigned`).
     * @param arg2 Unused (registration argument pointer).
     * @param arg3 Unused (number of arguments).
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return -EOPNOTSUPP for refused registration opcodes, or CAPIO_TO_KERNEL.
     */
    static CPResult_t ioUringRegister(long arg0, long arg1, long arg2, long arg3, long arg4,
                                      long arg5) {
        return CapioUring::ioUringRegister(static_cast<int>(arg0), static_cast<unsigned>(arg1));
    }
#endif // CAPIO_HAS_IO_URING

    /**
     * @brief Adapter for sync_file_range and sync_file_range2 (both take fd in @p arg0),
     * forwarding to CapioProcess::syncFileRange().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 Unused (offset or flags, depending on variant).
     * @param arg2 Unused (nbytes or offset).
     * @param arg3 Unused (flags or nbytes).
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return CAPIO_TO_KERNEL for non-CAPIO descriptors or in the FS variant.
     * @throws CapioUnimplementedException In the memory variant when @p arg0 is a CAPIO file.
     */
    static CPResult_t syncFileRange(long arg0, long arg1, long arg2, long arg3, long arg4,
                                    long arg5) {
        return CapioProcess::syncFileRange(static_cast<int>(arg0));
    }

    /**
     * @brief Adapter for umask(mask), forwarding to CapioProcess::umask().
     *
     * @param arg0 New file mode creation mask (`mode_t`).
     * @param arg1 Unused.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The previous umask value.
     */
    static CPResult_t umask(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioProcess::umask(static_cast<mode_t>(arg0));
    }

    /**
     * @brief Adapter for getcwd(buf, size), forwarding to CapioDirectory::getcwd().
     *
     * @param arg0 Destination buffer pointer (`char *`).
     * @param arg1 Buffer size in bytes (`size_t`).
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Path length including NUL terminator, -ERANGE, or CAPIO_TO_KERNEL.
     */
    static CPResult_t getcwd(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::getcwd(reinterpret_cast<char *>(arg0), static_cast<size_t>(arg1));
    }

    /**
     * @brief Adapter for getdents(fd, dirp, count), forwarding to CapioDirectory::getdents().
     *
     * @param arg0 Open directory descriptor (`int`).
     * @param arg1 Destination buffer pointer (`linux_dirent64 *`).
     * @param arg2 Buffer size in bytes (`off64_t`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Bytes written, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t getdents(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::getdents(static_cast<int>(arg0),
                                        reinterpret_cast<linux_dirent64 *>(arg1),
                                        static_cast<off64_t>(arg2));
    }

    /**
     * @brief Adapter for getdents64(fd, dirp, count), forwarding to CapioDirectory::getdents64().
     *
     * @param arg0 Open directory descriptor (`int`).
     * @param arg1 Destination buffer pointer (`linux_dirent64 *`).
     * @param arg2 Buffer size in bytes (`off64_t`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Bytes written, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t getdents64(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::getdents64(static_cast<int>(arg0),
                                          reinterpret_cast<linux_dirent64 *>(arg1),
                                          static_cast<off64_t>(arg2));
    }

    /**
     * @brief Adapter for mkdir(pathname, mode), forwarding to CapioDirectory::mkdir().
     *
     * @param arg0 Pointer to the NUL-terminated directory path (`const char *`).
     * @param arg1 Permission bits for the new directory (`mode_t`).
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t mkdir(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::mkdir(std::string_view(reinterpret_cast<const char *>(arg0)),
                                     static_cast<mode_t>(arg1));
    }

    /**
     * @brief Adapter for mkdirat(dirfd, pathname, mode), forwarding to CapioDirectory::mkdirAt().
     *
     * @param arg0 Base directory descriptor or AT_FDCWD (`int`).
     * @param arg1 Pointer to the NUL-terminated directory path (`const char *`).
     * @param arg2 Permission bits for the new directory (`mode_t`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t mkdirAt(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::mkdirAt(static_cast<int>(arg0),
                                       std::string_view(reinterpret_cast<const char *>(arg1)),
                                       static_cast<mode_t>(arg2));
    }

    /**
     * @brief Adapter for rmdir(pathname), forwarding to CapioDirectory::rmdir().
     *
     * @param arg0 Pointer to the NUL-terminated directory path (`const char *`).
     * @param arg1 Unused.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t rmdir(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::rmdir(std::string_view(reinterpret_cast<const char *>(arg0)));
    }

    /**
     * @brief Adapter for unlink(pathname), forwarding to CapioDirectory::unlink().
     *
     * @param arg0 Pointer to the NUL-terminated file path (`const char *`).
     * @param arg1 Unused.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t unlink(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::unlink(std::string_view(reinterpret_cast<const char *>(arg0)));
    }

    /**
     * @brief Adapter for unlinkat(dirfd, pathname, flags), forwarding to
     * CapioDirectory::unlinkAt().
     *
     * @param arg0 Base directory descriptor or AT_FDCWD (`int`).
     * @param arg1 Pointer to the NUL-terminated file or directory path (`const char *`).
     * @param arg2 Flags such as AT_REMOVEDIR (`int`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t unlinkAt(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::unlinkAt(static_cast<int>(arg0),
                                        std::string_view(reinterpret_cast<const char *>(arg1)),
                                        static_cast<int>(arg2));
    }

    /**
     * @brief Adapter for rename(oldpath, newpath), forwarding to CapioDirectory::rename().
     *
     * @param arg0 Pointer to the NUL-terminated source path (`const char *`).
     * @param arg1 Pointer to the NUL-terminated destination path (`const char *`).
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t rename(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::rename(reinterpret_cast<const char *>(arg0),
                                      reinterpret_cast<const char *>(arg1));
    }

    /**
     * @brief Adapter for renameat(olddirfd, oldpath, newdirfd, newpath), forwarding to
     * CapioDirectory::renameAt().
     *
     * @param arg0 Base directory descriptor for @p arg1 or AT_FDCWD (`int`).
     * @param arg1 Pointer to the NUL-terminated source path (`const char *`).
     * @param arg2 Base directory descriptor for @p arg3 or AT_FDCWD (`int`).
     * @param arg3 Pointer to the NUL-terminated destination path (`const char *`).
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t renameAt(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::renameAt(
            static_cast<int>(arg0), reinterpret_cast<const char *>(arg1), static_cast<int>(arg2),
            reinterpret_cast<const char *>(arg3));
    }

    /**
     * @brief Adapter for renameat2(olddirfd, oldpath, newdirfd, newpath, flags), forwarding to
     * CapioDirectory::renameAt2().
     *
     * @param arg0 Base directory descriptor for @p arg1 or AT_FDCWD (`int`).
     * @param arg1 Pointer to the NUL-terminated source path (`const char *`).
     * @param arg2 Base directory descriptor for @p arg3 or AT_FDCWD (`int`).
     * @param arg3 Pointer to the NUL-terminated destination path (`const char *`).
     * @param arg4 RENAME_* flags (`unsigned int`).
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t renameAt2(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioDirectory::renameAt2(
            static_cast<int>(arg0), reinterpret_cast<const char *>(arg1), static_cast<int>(arg2),
            reinterpret_cast<const char *>(arg3), static_cast<unsigned int>(arg4));
    }

    /**
     * @brief Adapter for lseek(fd, offset, whence), forwarding to CapioSeek::lseek().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 Byte offset (`off64_t`).
     * @param arg2 Reference point (SEEK_SET, SEEK_CUR, SEEK_END, SEEK_DATA, SEEK_HOLE) (`int`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Resulting offset, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t lseek(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioSeek::lseek(static_cast<int>(arg0), static_cast<off64_t>(arg1),
                                static_cast<int>(arg2));
    }

    /**
     * @brief Adapter for creat(pathname, mode), forwarding to CapioOpen::creat().
     *
     * @param arg0 Pointer to the NUL-terminated file path (`const char *`).
     * @param arg1 Permission bits (`mode_t`).
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The new file descriptor, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t creat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioOpen::creat(std::string_view(reinterpret_cast<const char *>(arg0)),
                                static_cast<mode_t>(arg1));
    }

    /**
     * @brief Adapter for open(pathname, flags, mode), forwarding to CapioOpen::open().
     *
     * @param arg0 Pointer to the NUL-terminated file path (`const char *`).
     * @param arg1 Open flags (`int`).
     * @param arg2 Permission bits for file creation (`mode_t`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The new file descriptor, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t open(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioOpen::open(std::string_view(reinterpret_cast<const char *>(arg0)),
                               static_cast<int>(arg1), static_cast<mode_t>(arg2));
    }

    /**
     * @brief Adapter for openat(dirfd, pathname, flags, mode), forwarding to CapioOpen::openAt().
     *
     * @param arg0 Base directory descriptor or AT_FDCWD (`int`).
     * @param arg1 Pointer to the NUL-terminated file path (`const char *`).
     * @param arg2 Open flags (`int`).
     * @param arg3 Permission bits for file creation (`mode_t`).
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return The new file descriptor, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t openAt(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioOpen::openAt(static_cast<int>(arg0),
                                 std::string_view(reinterpret_cast<const char *>(arg1)),
                                 static_cast<int>(arg2), static_cast<mode_t>(arg3));
    }

    /**
     * @brief Adapter for read(fd, buffer, count), forwarding to CapioRead::read().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 Destination buffer pointer (`void *`).
     * @param arg2 Maximum number of bytes to read (`off64_t`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Bytes read, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t read(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioRead::read(static_cast<int>(arg0), reinterpret_cast<void *>(arg1),
                               static_cast<off64_t>(arg2));
    }

    /**
     * @brief Adapter for readv(fd, iov, iovcnt), forwarding to CapioRead::readv().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 Pointer to scatter buffer array (`const struct iovec *`).
     * @param arg2 Number of entries in @p arg1 (`int`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Bytes read, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t readv(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioRead::readv(static_cast<int>(arg0),
                                reinterpret_cast<const struct iovec *>(arg1),
                                static_cast<int>(arg2));
    }

    /**
     * @brief Adapter for pread64(fd, buffer, count, offset), forwarding to CapioRead::pread().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 Unused (destination buffer pointer).
     * @param arg2 Maximum number of bytes to read (`off64_t`).
     * @param arg3 File offset (`off64_t`).
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return CAPIO_TO_KERNEL for non-CAPIO descriptors or in the FS variant.
     * @throws CapioUnimplementedException In the memory variant when @p arg0 is a CAPIO file.
     */
    static CPResult_t pread(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioRead::pread(static_cast<int>(arg0), static_cast<off64_t>(arg2),
                                static_cast<off64_t>(arg3));
    }

    /**
     * @brief Adapter for preadv(fd, iov, iovcnt, offset) and preadv2(fd, iov, iovcnt, offset,
     * flags), forwarding to CapioRead::preadv().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 Pointer to scatter buffer array (`const struct iovec *`).
     * @param arg2 Number of entries in @p arg1 (`int`).
     * @param arg3 File offset, or -1 for the current file offset in preadv2 (`off64_t`).
     * @param arg4 Unused (high offset word on 32-bit ABIs).
     * @param arg5 Unused (preadv2 flags).
     * @return CAPIO_TO_KERNEL for non-CAPIO descriptors or in the FS variant.
     * @throws CapioUnimplementedException In the memory variant when @p arg0 is a CAPIO file.
     */
    static CPResult_t preadv(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioRead::preadv(static_cast<int>(arg0),
                                 reinterpret_cast<const struct iovec *>(arg1),
                                 static_cast<int>(arg2), static_cast<off64_t>(arg3));
    }

    /**
     * @brief Adapter for write(fd, buffer, count), forwarding to CapioWrite::write().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 Source buffer pointer (`const void *`).
     * @param arg2 Number of bytes to write (`off64_t`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Bytes written, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t write(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioWrite::write(static_cast<int>(arg0), reinterpret_cast<const void *>(arg1),
                                 static_cast<off64_t>(arg2));
    }

    /**
     * @brief Adapter for writev(fd, iov, iovcnt), forwarding to CapioWrite::writev().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 Pointer to gather buffer array (`const struct iovec *`).
     * @param arg2 Number of entries in @p arg1 (`int`).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return Bytes written, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t writev(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioWrite::writev(static_cast<int>(arg0),
                                  reinterpret_cast<const struct iovec *>(arg1),
                                  static_cast<int>(arg2));
    }

    /**
     * @brief Adapter for stat(pathname, statbuf), forwarding to CapioStat::stat().
     *
     * @param arg0 Pointer to the NUL-terminated file path (`const char *`).
     * @param arg1 Destination `struct stat *` buffer.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t stat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::stat(reinterpret_cast<const char *>(arg0),
                               reinterpret_cast<struct stat *>(arg1));
    }

    /**
     * @brief Adapter for lstat(pathname, statbuf), forwarding to CapioStat::lstat().
     *
     * @param arg0 Pointer to the NUL-terminated file path (`const char *`).
     * @param arg1 Destination `struct stat *` buffer.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t lstat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::lstat(reinterpret_cast<const char *>(arg0),
                                reinterpret_cast<struct stat *>(arg1));
    }

    /**
     * @brief Adapter for fstat(fd, statbuf), forwarding to CapioStat::fstat().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 Destination `struct stat *` buffer.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t fstat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::fstat(static_cast<int>(arg0), reinterpret_cast<struct stat *>(arg1));
    }

    /**
     * @brief Adapter for newfstatat(dirfd, pathname, statbuf, flags), forwarding to
     * CapioStat::fstatat().
     *
     * @param arg0 Base directory descriptor or AT_FDCWD (`int`).
     * @param arg1 Pointer to the NUL-terminated file path (`const char *`).
     * @param arg2 Destination `struct stat *` buffer.
     * @param arg3 Call flags (`int`).
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t fstatat(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::fstatat(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                  reinterpret_cast<struct stat *>(arg2), static_cast<int>(arg3));
    }

    /**
     * @brief Adapter for statx(dirfd, pathname, flags, mask, statxbuf), forwarding to
     * CapioStat::statx().
     *
     * @param arg0 Base directory descriptor or AT_FDCWD (`int`).
     * @param arg1 Pointer to the NUL-terminated file path (`const char *`).
     * @param arg2 Call flags (`int`).
     * @param arg3 Requested STATX_* field mask (`int`).
     * @param arg4 Destination `struct statx *` buffer.
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t statx(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::statx(static_cast<int>(arg0), reinterpret_cast<const char *>(arg1),
                                static_cast<int>(arg2), static_cast<int>(arg3),
                                reinterpret_cast<struct statx *>(arg4));
    }

    /**
     * @brief Adapter for fstatfs(fd, buf), forwarding to CapioStat::fstatfs().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 Destination `struct statfs *` buffer.
     * @param arg2 Unused.
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return 0 on success, a negated errno, or CAPIO_TO_KERNEL.
     */
    static CPResult_t fstatfs(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioStat::fstatfs(static_cast<int>(arg0), reinterpret_cast<struct statfs *>(arg1));
    }

    /**
     * @brief Adapter for getxattr(pathname, name, value, size), forwarding to
     * CapioMetadata::getxattr().
     *
     * @param arg0 Pointer to the NUL-terminated file path (`const char *`).
     * @param arg1 Unused (attribute name).
     * @param arg2 Unused (value buffer).
     * @param arg3 Unused (buffer size).
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return -ENOTSUP for CAPIO paths in the memory variant, or CAPIO_TO_KERNEL.
     */
    static CPResult_t getxattr(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::getxattr(reinterpret_cast<const char *>(arg0));
    }

    /**
     * @brief Adapter for lgetxattr(pathname, name, value, size), forwarding to
     * CapioMetadata::lgetxattr().
     *
     * @param arg0 Pointer to the NUL-terminated file path (`const char *`).
     * @param arg1 Unused (attribute name).
     * @param arg2 Unused (value buffer).
     * @param arg3 Unused (buffer size).
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return -ENOTSUP for CAPIO paths in the memory variant, or CAPIO_TO_KERNEL.
     */
    static CPResult_t lgetxattr(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::lgetxattr(reinterpret_cast<const char *>(arg0));
    }

    /**
     * @brief Adapter for fgetxattr(fd, name, value, size), forwarding to
     * CapioMetadata::fgetxattr().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 Pointer to the NUL-terminated attribute name (`const char *`).
     * @param arg2 Unused (value buffer).
     * @param arg3 Unused (buffer size).
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return -ENODATA for "system.posix_acl_access" in the memory variant, or CAPIO_TO_KERNEL.
     * @throws CapioUnimplementedException In the memory variant for any other attribute on a
     * CAPIO file.
     */
    static CPResult_t fgetxattr(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::fgetxattr(static_cast<int>(arg0),
                                        reinterpret_cast<const char *>(arg1));
    }

    /**
     * @brief Adapter for flistxattr(fd, list, size), forwarding to CapioMetadata::flistxattr().
     *
     * @param arg0 File descriptor (`int`).
     * @param arg1 Unused (list buffer).
     * @param arg2 Unused (buffer size).
     * @param arg3 Unused.
     * @param arg4 Unused.
     * @param arg5 Unused.
     * @return -ENOTSUP for CAPIO files in the memory variant, or CAPIO_TO_KERNEL.
     */
    static CPResult_t flistxattr(long arg0, long arg1, long arg2, long arg3, long arg4, long arg5) {
        return CapioMetadata::flistxattr(static_cast<int>(arg0));
    }

    /**
     * @brief Build the compile-time syscall dispatch table indexed by kernel syscall number.
     *
     * Initializes every slot to notHandled() and populates slots for all CAPIO-handled syscalls
     * defined by the target architecture's kernel headers (`#ifdef SYS_*` and
     * `#ifdef CAPIO_HAS_IO_URING`).
     *
     * @return The populated constexpr dispatch table of size tableSize.
     */
    static constexpr std::array<CPHandler_t, tableSize> buildSyscallTable() {
        std::array<CPHandler_t, tableSize> table{0};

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
#ifdef SYS_clone
        table[SYS_clone] = clone;
#endif
#ifdef SYS_clone3
        table[SYS_clone3] = clone3;
#endif
#ifdef SYS_vfork
        table[SYS_vfork] = vfork;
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
#ifdef CAPIO_HAS_IO_URING
        table[SYS_io_uring_setup]    = ioUringSetup;
        table[SYS_io_uring_enter]    = ioUringEnter;
        table[SYS_io_uring_register] = ioUringRegister;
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

#endif // CAPIO_POSIX_SYSCALL_CAPIO_SYSCALL_ADAPTER_HPP
