#ifndef CAPIO_POSIX_HANDLERS_CAPIO_DIRECTORY_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_DIRECTORY_HPP

#include <filesystem>
#include <string_view>

#include <sys/types.h>

#include "common/dirent.hpp"

#include "utils/types.hpp"

/**
 * What CAPIO does for the system calls that act on directories and names: mkdir, rmdir, unlink,
 * rename, getdents, chdir and getcwd. Each member returns CAPIO_TO_KERNEL for a call that is not
 * on CAPIO files, so that the kernel runs it; otherwise it returns what the call returns, or the
 * negated errno.
 *
 * The members do not read the arguments of a system call: an entry point extracts and casts them.
 */
class CapioDirectory {
    /**
     * unlink or rmdir of an absolute path.
     *
     * @param abs_path the absolute path
     * @param tid the thread making the call
     * @param is_dir whether the call is an rmdir
     * @return the result of the call, or CAPIO_TO_KERNEL if @p abs_path is not a CAPIO path
     */
    static CPResult_t unlinkAbs(const std::filesystem::path &abs_path, long tid, bool is_dir);

    /**
     * getdents and getdents64: a CAPIO directory is read as read reads a file.
     *
     * @param fd the descriptor of the directory
     * @param buffer where the entries are written
     * @param count the size of @p buffer
     * @param is64bit whether the call is getdents64
     * @return the bytes written, or CAPIO_TO_KERNEL if the kernel lists the directory
     */
    static CPResult_t readEntries(int fd, linux_dirent64 *buffer, off64_t count, bool is64bit);

    /**
     * Set the current directory of CAPIO to the one of the kernel, after the kernel changed it.
     */
    static void followKernelCurrentDir();

  public:
    /**
     * mkdir.
     *
     * @param pathname the directory
     * @param mode its permissions
     * @param tid the thread making the call
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t mkdir(const std::string_view &pathname, const mode_t mode, const long tid);

    /**
     * mkdirat.
     *
     * @param dirfd the directory a relative @p pathname starts from
     * @param pathname the directory
     * @param mode its permissions
     * @param tid the thread making the call
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t mkdirAt(int dirfd, const std::string_view &pathname, mode_t mode, long tid);

    /**
     * rmdir.
     *
     * @param pathname the directory
     * @param tid the thread making the call
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t rmdir(const std::string_view &pathname, long tid);

    /**
     * unlink.
     *
     * @param pathname the file
     * @param tid the thread making the call
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t unlink(const std::string_view &pathname, const long tid);

    /**
     * unlinkat.
     *
     * @param dirfd the directory a relative @p pathname starts from
     * @param pathname the file or directory
     * @param flags AT_REMOVEDIR for an rmdir
     * @param tid the thread making the call
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t unlinkAt(int dirfd, const std::string_view &pathname, int flags, long tid);

    /**
     * rename.
     *
     * @param oldpath the name of the file
     * @param newpath its new name
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t rename(const char *oldpath, const char *newpath);

    /**
     * renameat.
     *
     * @param olddirfd the directory a relative @p oldpath starts from
     * @param oldpath the name of the file
     * @param newdirfd the directory a relative @p newpath starts from
     * @param newpath its new name
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t renameAt(const int olddirfd, const char *oldpath, const int newdirfd,
                               const char *newpath);

    /**
     * renameat2.
     *
     * @param olddirfd the directory a relative @p oldpath starts from
     * @param oldpath the name of the file
     * @param newdirfd the directory a relative @p newpath starts from
     * @param newpath its new name
     * @param flags the RENAME_* flags
     * @return the result of the call, or CAPIO_TO_KERNEL
     */
    static CPResult_t renameAt2(const int olddirfd, const char *oldpath, const int newdirfd,
                                const char *newpath, const unsigned int flags);

    /**
     * getdents.
     *
     * @param fd the descriptor of the directory
     * @param buffer where the entries are written
     * @param count the size of @p buffer
     * @return the bytes written, or CAPIO_TO_KERNEL
     */
    static CPResult_t getdents(const int fd, linux_dirent64 *buffer, const off64_t count);

    /**
     * getdents64.
     *
     * @param fd the descriptor of the directory
     * @param buffer where the entries are written
     * @param count the size of @p buffer
     * @return the bytes written, or CAPIO_TO_KERNEL
     */
    static CPResult_t getdents64(const int fd, linux_dirent64 *buffer, const off64_t count);

    /**
     * chdir. A CAPIO directory may not be on the file system, so the kernel is not given the call
     * for it in the memory variant.
     *
     * @param pathname the new current directory
     * @return the result of the call
     */
    static CPResult_t chdir(const std::string_view &pathname);

    /**
     * fchdir.
     *
     * @param fd the descriptor of the new current directory
     * @return the result of the call
     */
    static CPResult_t fchdir(const int fd);

    /**
     * getcwd.
     *
     * @param buf where the path is written
     * @param size the size of @p buf
     * @return the length of the path with its terminator, -ERANGE, or CAPIO_TO_KERNEL
     */
    static CPResult_t getcwd(char *buf, const size_t size);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_DIRECTORY_HPP
