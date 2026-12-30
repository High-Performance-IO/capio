/**
 * @file capio_directory.hpp
 * @brief Handler declarations for directory, namespace, and working-directory system calls.
 */

#ifndef CAPIO_POSIX_HANDLERS_CAPIO_DIRECTORY_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_DIRECTORY_HPP

#include <filesystem>
#include <string_view>

#include <sys/types.h>

#include "common/dirent.hpp"

#include "utils/types.hpp"

/**
 * @brief Handler for directory, path-namespace, and working-directory system calls.
 *
 * Implements mkdir, mkdirat, rmdir, unlink, unlinkat, rename, renameat, renameat2, getdents,
 * getdents64, chdir, fchdir, and getcwd. Invoked by CapioSyscallAdapter after extracting raw
 * syscall arguments.
 *
 * In the memory variant, directory and namespace mutations are served through ClientRequests and
 * tracked in FileDescriptorTable and ProcessState (including a virtual current working directory
 * when inside CAPIO_DIR). In the FS variant, Kernel executes real filesystem operations while
 * CAPIO coordinates producer registration, directory listing consent, and path updates with the
 * server.
 *
 * Each public member returns a CPResult_t: the syscall result, a negated errno, or
 * CAPIO_TO_KERNEL when the call does not target a CAPIO path or descriptor.
 */
class CapioDirectory {
    /**
     * @brief Unlink a file or remove a directory given its resolved absolute path.
     *
     * Delegates to rmdir() when @p is_dir is true. Terminates via ERR_EXIT if asked to unlink
     * CAPIO_DIR itself. In the memory variant, issues ClientRequests::unlink() and updates
     * FileDescriptorTable; in the FS variant, calls Kernel::unlinkAt() and removes the path from
     * FileDescriptorTable on success.
     *
     * @param abs_path The resolved absolute path to remove.
     * @param is_dir True if removing a directory (AT_REMOVEDIR), false for a file.
     * @return 0 on success, a negated errno on failure (e.g., -ENOENT, -EIO), or CAPIO_TO_KERNEL
     * if @p abs_path is outside CAPIO_DIR or excluded by the server.
     */
    static CPResult_t unlinkAbs(const std::filesystem::path &abs_path, bool is_dir);

    /**
     * @brief Shared implementation of getdents(2) and getdents64(2) for a CAPIO directory fd.
     *
     * Reads formatted directory entries through the read cache. In the FS variant, if the server
     * replies with KERNEL_LISTS_MARKER (or the descriptor was already marked kernel-listed),
     * marks the descriptor as kernel-listed and returns CAPIO_TO_KERNEL so the kernel lists the
     * real directory directly.
     *
     * @param fd The open directory descriptor.
     * @param buffer Destination buffer for directory entries.
     * @param count Size of @p buffer in bytes.
     * @param is64bit True for getdents64, false for getdents.
     * @return The number of bytes written to @p buffer (0 at end of directory), a negated errno on
     * failure, or CAPIO_TO_KERNEL if the kernel lists the directory.
     */
    static CPResult_t readEntries(int fd, linux_dirent64 *buffer, off64_t count, bool is64bit);

    /**
     * @brief Synchronize ProcessState's tracked current directory with the kernel's working
     * directory via Kernel::getcwd().
     */
    static void followKernelCurrentDir();

  public:
    /**
     * @brief Handle mkdir(2), delegating to mkdirAt() with AT_FDCWD.
     *
     * @param pathname The directory path to create.
     * @param mode The permission bits for the new directory (masked by umask).
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL for a non-CAPIO path.
     */
    static CPResult_t mkdir(const std::string_view &pathname, const mode_t mode);

    /**
     * @brief Handle mkdirat(2).
     *
     * Resolves relative paths against @p dirfd (or CAPIO's working directory for AT_FDCWD). In the
     * memory variant, requests directory creation on the server via ClientRequests::mkdir() with
     * the process umask applied and records the path in FileDescriptorTable. In the FS variant,
     * calls Kernel::mkdirAt() and registers the created directory via ClientRequests::createFs().
     *
     * @param dirfd Base directory descriptor for a relative @p pathname, or AT_FDCWD.
     * @param pathname The directory path to create.
     * @param mode The permission bits for the new directory.
     * @return 0 on success, a negated errno on failure (e.g., -EEXIST), or CAPIO_TO_KERNEL for a
     * forbidden, unresolvable, or non-CAPIO path.
     */
    static CPResult_t mkdirAt(int dirfd, const std::string_view &pathname, mode_t mode);

    /**
     * @brief Handle rmdir(2).
     *
     * In the FS variant, calls Kernel::unlinkAt() with AT_REMOVEDIR and removes the path from
     * FileDescriptorTable on success. In the memory variant, sends ClientRequests::rmdir() and
     * maps server replies (excluded -> CAPIO_TO_KERNEL, missing -> -ENOENT, removed -> 0).
     *
     * @param pathname The directory path to remove.
     * @return 0 on success, a negated errno on failure (e.g., -ENOENT), or CAPIO_TO_KERNEL for a
     * forbidden, unresolvable, non-CAPIO, or server-excluded path.
     */
    static CPResult_t rmdir(const std::string_view &pathname);

    /**
     * @brief Handle unlink(2), delegating to unlinkAt() with AT_FDCWD and flags = 0.
     *
     * @param pathname The file path to unlink.
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL for a non-CAPIO path.
     */
    static CPResult_t unlink(const std::string_view &pathname);

    /**
     * @brief Handle unlinkat(2).
     *
     * Resolves relative paths against @p dirfd (or CAPIO's working directory for AT_FDCWD) and
     * delegates to unlinkAbs(), treating AT_REMOVEDIR as rmdir().
     *
     * @param dirfd Base directory descriptor for a relative @p pathname, or AT_FDCWD.
     * @param pathname The file or directory path to remove.
     * @param flags 0 to unlink a file, or AT_REMOVEDIR to remove a directory.
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL for a forbidden,
     * unresolvable, non-CAPIO, or server-excluded path.
     */
    static CPResult_t unlinkAt(int dirfd, const std::string_view &pathname, int flags);

    /**
     * @brief Handle rename(2), delegating to renameAt2() with AT_FDCWD and flags = 0.
     *
     * @param oldpath Current path of the file or directory, NUL-terminated.
     * @param newpath New path for the file or directory, NUL-terminated.
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL when neither path is
     * under CAPIO_DIR.
     */
    static CPResult_t rename(const char *oldpath, const char *newpath);

    /**
     * @brief Handle renameat(2), delegating to renameAt2() with flags = 0.
     *
     * @param olddirfd Base directory descriptor for a relative @p oldpath, or AT_FDCWD.
     * @param oldpath Current path of the file or directory, NUL-terminated.
     * @param newdirfd Base directory descriptor for a relative @p newpath, or AT_FDCWD.
     * @param newpath New path for the file or directory, NUL-terminated.
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL when neither path is
     * under CAPIO_DIR.
     */
    static CPResult_t renameAt(const int olddirfd, const char *oldpath, const int newdirfd,
                               const char *newpath);

    /**
     * @brief Handle renameat2(2).
     *
     * In the FS variant, calls Kernel::renameAt2() and, on success (except for self-rename or
     * RENAME_EXCHANGE), updates FileDescriptorTable and notifies the server via
     * ClientRequests::renameFs(). In the memory variant, supports only RENAME_NOREPLACE (other
     * flags return -EINVAL), validates existence, self-rename, subtree/non-directory prefixes, and
     * target replacement, updates FileDescriptorTable, and either calls ClientRequests::rename()
     * (when @p oldpath is a CAPIO path) or copies an external file into CAPIO_DIR.
     *
     * @param olddirfd Base directory descriptor for a relative @p oldpath, or AT_FDCWD.
     * @param oldpath Current path of the file or directory, NUL-terminated.
     * @param newdirfd Base directory descriptor for a relative @p newpath, or AT_FDCWD.
     * @param newpath New path for the file or directory, NUL-terminated.
     * @param flags RENAME_* flags (e.g., RENAME_NOREPLACE, RENAME_EXCHANGE).
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL when either path is
     * empty/unresolvable, neither path is a CAPIO path, or @p oldpath is excluded by the server.
     */
    static CPResult_t renameAt2(const int olddirfd, const char *oldpath, const int newdirfd,
                                const char *newpath, const unsigned int flags);

    /**
     * @brief Handle getdents(2), delegating to readEntries() with is64bit = false.
     *
     * @param fd The open directory descriptor.
     * @param buffer Destination buffer for directory entries.
     * @param count Size of @p buffer in bytes.
     * @return The number of bytes written (0 at end of directory), a negated errno on failure, or
     * CAPIO_TO_KERNEL if the kernel lists the directory.
     */
    static CPResult_t getdents(const int fd, linux_dirent64 *buffer, const off64_t count);

    /**
     * @brief Handle getdents64(2), delegating to readEntries() with is64bit = true.
     *
     * @param fd The open directory descriptor.
     * @param buffer Destination buffer for directory entries.
     * @param count Size of @p buffer in bytes.
     * @return The number of bytes written (0 at end of directory), a negated errno on failure, or
     * CAPIO_TO_KERNEL if the kernel lists the directory.
     */
    static CPResult_t getdents64(const int fd, linux_dirent64 *buffer, const off64_t count);

    /**
     * @brief Handle chdir(2).
     *
     * In the memory variant, a CAPIO directory need not exist on the host filesystem, so CAPIO
     * validates existence and directory type via ClientRequests and updates ProcessState's working
     * directory without calling Kernel::chdir() (unless the path is excluded by the server). In
     * the FS variant, CAPIO waits for consent on a CAPIO directory and then calls Kernel::chdir().
     * For non-CAPIO paths, calls Kernel::chdir() and synchronizes ProcessState via
     * followKernelCurrentDir().
     *
     * @param pathname Path of the new current working directory.
     * @return 0 on success, a negated errno on failure (e.g., -ENOENT, -ENOTDIR, -EIO), or
     * CAPIO_TO_KERNEL for a forbidden path.
     */
    static CPResult_t chdir(const std::string_view &pathname);

    /**
     * @brief Handle fchdir(2).
     *
     * In the memory variant, if @p fd is a CAPIO file descriptor, updates ProcessState's working
     * directory directly. Otherwise (including all calls in the FS variant), calls
     * Kernel::fchdir() and synchronizes ProcessState via followKernelCurrentDir() on success.
     *
     * @param fd Descriptor of the new current working directory.
     * @return 0 on success, or a negated errno on failure.
     */
    static CPResult_t fchdir(const int fd);

    /**
     * @brief Handle getcwd(2).
     *
     * Always returns CAPIO_TO_KERNEL in the FS variant, and in the memory variant whenever
     * ProcessState's current directory is outside CAPIO_DIR. When inside CAPIO_DIR in the memory
     * variant, copies the tracked path and its NUL terminator into @p buf.
     *
     * @param buf Destination buffer for the current working directory path.
     * @param size Size of @p buf in bytes.
     * @return The length of the path including its NUL terminator, -ERANGE if @p size is too
     * small, or CAPIO_TO_KERNEL if the kernel answers the call.
     */
    static CPResult_t getcwd(char *buf, const size_t size);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_DIRECTORY_HPP
