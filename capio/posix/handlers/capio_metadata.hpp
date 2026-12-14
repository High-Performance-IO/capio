#ifndef CAPIO_POSIX_HANDLERS_CAPIO_METADATA_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_METADATA_HPP

#include <string_view>

#include <sys/types.h>

#include "utils/types.hpp"

/**
 * What CAPIO does for the system calls on the attributes of a file: chmod, chown and the extended
 * attributes.
 *
 * In the FS variant the files are real and the kernel runs the calls; chmod and chown wait for the
 * file first. In the memory variant the server keeps the permissions and the owner, without
 * checking them, and a CAPIO file has no extended attributes.
 *
 * The members do not read the arguments of a system call: CapioSyscallAdapter does that.
 */
class CapioMetadata {
  private:
    /**
     * What chmod, fchmodat, chown and fchownat share: set @p mode, @p uid and @p gid, of which
     * those equal to CAPIO_ATTRIBUTE_UNCHANGED are left as they are. With AT_EMPTY_PATH and an
     * empty path, the target is @p dirfd itself. A path that is not a CAPIO one goes to the
     * kernel.
     *
     * @param dirfd the directory a relative path starts from, or AT_FDCWD
     * @param pathname the file, NUL terminated
     * @param flags AT_EMPTY_PATH, or 0
     * @param mode the new permissions
     * @param uid the new owner
     * @param gid the new group
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t changeMetadata(int dirfd, const char *pathname, int flags, mode_t mode,
                                     uid_t uid, gid_t gid);

  public:
    /**
     * chmod.
     *
     * @param pathname the file, NUL terminated
     * @param mode the permissions; only the bits of 07777 count
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t chmod(const char *pathname, mode_t mode);

    /**
     * fchmod.
     *
     * @param fd the descriptor
     * @param mode the permissions; only the bits of 07777 count
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t fchmod(int fd, mode_t mode);

    /**
     * fchmodat.
     *
     * @param dirfd the directory a relative path starts from, or AT_FDCWD
     * @param pathname the file, NUL terminated
     * @param mode the permissions; only the bits of 07777 count
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t fchmodat(int dirfd, const char *pathname, mode_t mode);

    /**
     * chown.
     *
     * @param pathname the file, NUL terminated
     * @param uid the new owner, -1 to keep it
     * @param gid the new group, -1 to keep it
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t chown(const char *pathname, uid_t uid, gid_t gid);

    /**
     * fchown.
     *
     * @param fd the descriptor
     * @param uid the new owner, -1 to keep it
     * @param gid the new group, -1 to keep it
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t fchown(int fd, uid_t uid, gid_t gid);

    /**
     * fchownat.
     *
     * @param dirfd the directory a relative path starts from, or AT_FDCWD
     * @param pathname the file, NUL terminated
     * @param uid the new owner, -1 to keep it
     * @param gid the new group, -1 to keep it
     * @param flags AT_EMPTY_PATH, or 0
     * @return 0, a negated errno, or CAPIO_TO_KERNEL if the kernel runs the call
     */
    static CPResult_t fchownat(int dirfd, const char *pathname, uid_t uid, gid_t gid, int flags);

    /**
     * getxattr.
     *
     * @param path the file, NUL terminated
     * @return -ENOTSUP for a CAPIO file in the memory variant, else CAPIO_TO_KERNEL
     */
    static CPResult_t getxattr(const char *path);

    /**
     * lgetxattr, which is getxattr: CAPIO paths have no symlinks.
     *
     * @param path the file, NUL terminated
     * @return -ENOTSUP for a CAPIO file in the memory variant, else CAPIO_TO_KERNEL
     */
    static CPResult_t lgetxattr(const char *path);

    /**
     * flistxattr.
     *
     * @param fd the descriptor
     * @return -ENOTSUP for a CAPIO file in the memory variant, else CAPIO_TO_KERNEL
     */
    static CPResult_t flistxattr(int fd);

    /**
     * fgetxattr. The memory variant answers ENODATA for the access control list, which tools
     * such as ls and cp ask for.
     *
     * @param fd the descriptor
     * @param name the attribute asked for
     * @return -ENODATA, or CAPIO_TO_KERNEL; the memory variant throws CapioUnimplementedException
     * for another attribute of a CAPIO file
     */
    static CPResult_t fgetxattr(int fd, std::string_view name);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_METADATA_HPP
