#ifndef CAPIO_POSIX_UTILS_KERNEL_HPP
#define CAPIO_POSIX_UTILS_KERNEL_HPP

#include <cstddef>

#include <sys/stat.h>
#include <sys/types.h>

#include "common/constants.hpp"

struct statfs;
struct statx;
#ifdef CAPIO_HAS_IO_URING
struct io_uring_params;
#endif

/**
 * The calls that the posix component makes to the kernel itself: those of the work that its
 * handlers leave to the kernel, and those of its own state. They do not go through the hook of the
 * library, which would handle them again.
 *
 * Each member makes the system call of its name, with the arguments of the kernel, and returns its
 * result or the negated errno value. src/kernel.cpp makes them with syscall_no_intercept. A program
 * that runs the handlers without intercepting the system calls, on a system that is not Linux,
 * builds its own source file of this class instead.
 */
class Kernel {
  public:
    /**
     * @param dirfd directory that a relative @p path starts from
     * @param path file to open
     * @param flags O_* flags
     * @param mode permissions of a file that is created
     * @return the new descriptor, or the negated errno value
     */
    static long openAt(int dirfd, const char *path, int flags, mode_t mode = 0);

    /**
     * @param fd descriptor to close
     * @return 0, or the negated errno value
     */
    static long close(int fd);

    /**
     * @param first first descriptor to close
     * @param last last descriptor to close
     * @param flags CLOSE_RANGE_* flags
     * @return 0, or the negated errno value
     */
    static long closeRange(unsigned first, unsigned last, unsigned flags);

    /**
     * @param fd descriptor to duplicate
     * @return the new descriptor, or the negated errno value
     */
    static long dup(int fd);

    /**
     * dup3 with no flags where the architecture has no dup2.
     *
     * @param fd descriptor to duplicate
     * @param fd2 descriptor to duplicate it onto
     * @return @p fd2, or the negated errno value
     */
    static long dup2(int fd, int fd2);

    /**
     * @param fd descriptor to duplicate
     * @param fd2 descriptor to duplicate it onto
     * @param flags O_CLOEXEC or 0
     * @return @p fd2, or the negated errno value
     */
    static long dup3(int fd, int fd2, int flags);

    /**
     * @param fd descriptor to operate on
     * @param cmd F_* command
     * @param arg argument of @p cmd
     * @return what @p cmd returns, or the negated errno value
     */
    static long fcntl(int fd, int cmd, long arg = 0);

    /**
     * @param fd descriptor to move the offset of
     * @param offset new offset, from @p whence
     * @param whence SEEK_* origin
     * @return the new offset, or the negated errno value
     */
    static long lseek(int fd, off64_t offset, int whence);

    /**
     * @param fd descriptor to read from
     * @param buffer where the bytes go
     * @param count bytes to read at most
     * @return the bytes read, or the negated errno value
     */
    static long read(int fd, void *buffer, size_t count);

    /**
     * @param fd descriptor to write to
     * @param buffer bytes to write
     * @param count number of bytes
     * @return the bytes written, or the negated errno value
     */
    static long write(int fd, const void *buffer, size_t count);

    /**
     * @param fd descriptor to read from
     * @param buffer where the bytes go
     * @param count bytes to read at most
     * @param offset where to read in the file
     * @return the bytes read, or the negated errno value
     */
    static long pread(int fd, void *buffer, size_t count, off64_t offset);

    /**
     * @param fd descriptor to write to
     * @param buffer bytes to write
     * @param count number of bytes
     * @param offset where to write in the file
     * @return the bytes written, or the negated errno value
     */
    static long pwrite(int fd, const void *buffer, size_t count, off64_t offset);

    /**
     * @param fd descriptor of the file
     * @param length new size of the file
     * @return 0, or the negated errno value
     */
    static long ftruncate(int fd, off64_t length);

    /**
     * @param fd descriptor of the file
     * @return 0, or the negated errno value
     */
    static long fdatasync(int fd);

    /**
     * @param fd descriptor of the file
     * @param info where the metadata goes
     * @return 0, or the negated errno value
     */
    static long fstat(int fd, struct stat *info);

    /**
     * newfstatat.
     *
     * @param dirfd directory that a relative @p path starts from
     * @param path file to look at
     * @param info where the metadata goes
     * @param flags AT_* flags
     * @return 0, or the negated errno value
     */
    static long fstatAt(int dirfd, const char *path, struct stat *info, int flags);

    /**
     * @param dirfd directory that a relative @p path starts from
     * @param path file to look at
     * @param flags AT_* flags
     * @param mask STATX_* fields wanted
     * @param info where the metadata goes
     * @return 0, or the negated errno value
     */
    static long statx(int dirfd, const char *path, int flags, unsigned mask, struct statx *info);

    /**
     * @param path a file of the file system
     * @param info where the metadata of the file system goes
     * @return 0, or the negated errno value
     */
    static long statfs(const char *path, struct statfs *info);

    /**
     * @param dirfd directory that a relative @p path starts from
     * @param path file to check
     * @param mode F_OK, or R_OK, W_OK and X_OK
     * @return 0, or the negated errno value
     */
    static long faccessAt(int dirfd, const char *path, int mode);

    /**
     * @param dirfd directory that a relative @p path starts from
     * @param path directory to create
     * @param mode its permissions
     * @return 0, or the negated errno value
     */
    static long mkdirAt(int dirfd, const char *path, mode_t mode);

    /**
     * @param dirfd directory that a relative @p path starts from
     * @param path file or directory to remove
     * @param flags AT_REMOVEDIR or 0
     * @return 0, or the negated errno value
     */
    static long unlinkAt(int dirfd, const char *path, int flags);

    /**
     * @param olddirfd directory that a relative @p oldpath starts from
     * @param oldpath file to rename
     * @param newdirfd directory that a relative @p newpath starts from
     * @param newpath its new name
     * @param flags RENAME_* flags
     * @return 0, or the negated errno value
     */
    static long renameAt2(int olddirfd, const char *oldpath, int newdirfd, const char *newpath,
                          unsigned flags);

    /**
     * @param dirfd directory that a relative @p path starts from
     * @param path symbolic link to read
     * @param buffer where its target goes, not terminated
     * @param size size of @p buffer
     * @return the length of the target, or the negated errno value
     */
    static long readlinkAt(int dirfd, const char *path, char *buffer, size_t size);

    /**
     * @param path new current directory
     * @return 0, or the negated errno value
     */
    static long chdir(const char *path);

    /**
     * @param fd descriptor of the new current directory
     * @return 0, or the negated errno value
     */
    static long fchdir(int fd);

    /**
     * @param buffer where the path goes
     * @param size size of @p buffer
     * @return the length of the path with its terminator, or the negated errno value
     */
    static long getcwd(char *buffer, size_t size);

    /**
     * @param address where to map, or nullptr
     * @param length bytes to map
     * @param protection PROT_* flags
     * @param flags MAP_* flags
     * @param fd file to map, or -1
     * @param offset where the mapping starts in the file
     * @return the address of the mapping, or the negated errno value
     */
    static long mmap(void *address, size_t length, int protection, int flags, int fd,
                     off64_t offset);

    /**
     * @param address start of the mapping
     * @param length its bytes
     * @return 0, or the negated errno value
     */
    static long munmap(void *address, size_t length);

    /// @return the id of the process
    static long getpid();

    /// @return the id of the parent of the process
    static long getppid();

    /// @return the id of the thread
    static long gettid();

    /**
     * Only where the architecture has the system call fork.
     *
     * @return the id of the child in the parent, 0 in the child, or the negated errno value
     */
    static long fork();

    /**
     * @param mask new umask
     * @return the previous umask
     */
    static long umask(mode_t mask);

    /**
     * End the process, with all its threads.
     *
     * @param status exit status
     * @return nothing: it does not return
     */
    static long exitGroup(int status);

#ifdef CAPIO_HAS_IO_URING
    /**
     * @param entries size of the submission queue
     * @param params parameters of the ring, filled by the kernel
     * @return the descriptor of the ring, or the negated errno value
     */
    static long ioUringSetup(unsigned entries, io_uring_params *params);

    /**
     * @param fd descriptor of the ring
     * @param toSubmit SQEs to submit
     * @param minComplete completions to wait for
     * @param flags IORING_ENTER_* flags
     * @param arg signal mask, or extended argument
     * @param argSize size of @p arg
     * @return the SQEs submitted, or the negated errno value
     */
    static long ioUringEnter(int fd, unsigned toSubmit, unsigned minComplete, unsigned flags,
                             long arg, long argSize);

    /**
     * @param fd descriptor of the ring
     * @param opcode IORING_REGISTER_* operation
     * @param arg argument of @p opcode
     * @param count number of elements of @p arg
     * @return what @p opcode returns, or the negated errno value
     */
    static long ioUringRegister(int fd, unsigned opcode, void *arg, unsigned count);
#endif
};

#endif // CAPIO_POSIX_UTILS_KERNEL_HPP
