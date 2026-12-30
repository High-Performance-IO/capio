/**
 * @file capio_metadata.hpp
 * @brief Handler declarations for file-attribute and extended-attribute system calls.
 */

#ifndef CAPIO_POSIX_HANDLERS_CAPIO_METADATA_HPP
#define CAPIO_POSIX_HANDLERS_CAPIO_METADATA_HPP

#include <string_view>

#include <sys/types.h>

#include "utils/types.hpp"

/**
 * @brief Handler for file-attribute and extended-attribute system calls: chmod, fchmod, fchmodat,
 * chown, fchown, fchownat, getxattr, lgetxattr, flistxattr, and fgetxattr.
 *
 * Invoked by CapioSyscallAdapter after extracting raw syscall arguments. In the FS variant, the
 * files live on the host filesystem, so chmod and chown variants wait for consent via
 * cache->requestConsent() before returning CAPIO_TO_KERNEL, and extended-attribute calls pass
 * straight through to the kernel. In the memory variant, permission and ownership updates are
 * forwarded to the server through ClientRequests::setattr() without permission enforcement, and
 * CAPIO files expose no extended attributes.
 *
 * Each public member returns a CPResult_t: 0 on success, a negated errno on failure, or
 * CAPIO_TO_KERNEL when the kernel should run the call.
 */
class CapioMetadata {
  private:
    /**
     * @brief Shared implementation for chmod, fchmodat, chown, and fchownat.
     *
     * Updates @p mode, @p uid, and @p gid on the target file, leaving any attribute equal to
     * CAPIO_ATTRIBUTE_UNCHANGED untouched. When @p pathname is empty and AT_EMPTY_PATH is set in
     * @p flags, targets @p dirfd directly. In the FS variant, waits for consent and returns
     * CAPIO_TO_KERNEL; in the memory variant, updates metadata via ClientRequests::setattr().
     *
     * @param dirfd Base directory descriptor for a relative path, target descriptor with
     * AT_EMPTY_PATH, or AT_FDCWD.
     * @param pathname Target path, NUL-terminated (or empty with AT_EMPTY_PATH).
     * @param flags Call flags (AT_EMPTY_PATH or 0).
     * @param mode New permission bits, or CAPIO_ATTRIBUTE_UNCHANGED.
     * @param uid New owner user ID, or CAPIO_ATTRIBUTE_UNCHANGED.
     * @param gid New owner group ID, or CAPIO_ATTRIBUTE_UNCHANGED.
     * @return 0 on success, a negated errno (-EFAULT for null @p pathname, -ENOENT if not found),
     * or CAPIO_TO_KERNEL if the kernel runs the call.
     */
    static CPResult_t changeMetadata(int dirfd, const char *pathname, int flags, mode_t mode,
                                     uid_t uid, gid_t gid);

  public:
    /**
     * @brief Handle chmod(2), delegating to changeMetadata() with AT_FDCWD.
     *
     * @param pathname Target file path, NUL-terminated.
     * @param mode New permission bits; masked to 07777.
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL if the kernel runs the
     * call.
     */
    static CPResult_t chmod(const char *pathname, mode_t mode);

    /**
     * @brief Handle fchmod(2).
     *
     * In the memory variant, updates the permission bits (masked to 07777) on the server via
     * ClientRequests::setattr(). In the FS variant, waits for consent on the descriptor's path
     * and returns CAPIO_TO_KERNEL.
     *
     * @param fd The file descriptor.
     * @param mode New permission bits; masked to 07777.
     * @return 0 on success, -ENOENT if the server has no entry for @p fd, or CAPIO_TO_KERNEL if
     * @p fd is not a CAPIO file or the FS variant delegates to the kernel.
     */
    static CPResult_t fchmod(int fd, mode_t mode);

    /**
     * @brief Handle fchmodat(2), delegating to changeMetadata() with flags = 0.
     *
     * @param dirfd Base directory descriptor for a relative path, or AT_FDCWD.
     * @param pathname Target file path, NUL-terminated.
     * @param mode New permission bits; masked to 07777.
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL if the kernel runs the
     * call.
     */
    static CPResult_t fchmodat(int dirfd, const char *pathname, mode_t mode);

    /**
     * @brief Handle chown(2), delegating to changeMetadata() with AT_FDCWD.
     *
     * @param pathname Target file path, NUL-terminated.
     * @param uid New owner user ID, or `static_cast<uid_t>(-1)` to leave unchanged.
     * @param gid New owner group ID, or `static_cast<gid_t>(-1)` to leave unchanged.
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL if the kernel runs the
     * call.
     */
    static CPResult_t chown(const char *pathname, uid_t uid, gid_t gid);

    /**
     * @brief Handle fchown(2).
     *
     * In the memory variant, updates owner and group IDs on the server via
     * ClientRequests::setattr(). In the FS variant, waits for consent on the descriptor's path
     * and returns CAPIO_TO_KERNEL.
     *
     * @param fd The file descriptor.
     * @param uid New owner user ID, or `static_cast<uid_t>(-1)` to leave unchanged.
     * @param gid New owner group ID, or `static_cast<gid_t>(-1)` to leave unchanged.
     * @return 0 on success, -ENOENT if the server has no entry for @p fd, or CAPIO_TO_KERNEL if
     * @p fd is not a CAPIO file or the FS variant delegates to the kernel.
     */
    static CPResult_t fchown(int fd, uid_t uid, gid_t gid);

    /**
     * @brief Handle fchownat(2), delegating to changeMetadata().
     *
     * @param dirfd Base directory descriptor for a relative path, target descriptor with
     * AT_EMPTY_PATH, or AT_FDCWD.
     * @param pathname Target file path, NUL-terminated (or empty with AT_EMPTY_PATH).
     * @param uid New owner user ID, or `static_cast<uid_t>(-1)` to leave unchanged.
     * @param gid New owner group ID, or `static_cast<gid_t>(-1)` to leave unchanged.
     * @param flags Call flags (AT_EMPTY_PATH or 0).
     * @return 0 on success, a negated errno on failure, or CAPIO_TO_KERNEL if the kernel runs the
     * call.
     */
    static CPResult_t fchownat(int dirfd, const char *pathname, uid_t uid, gid_t gid, int flags);

    /**
     * @brief Handle getxattr(2).
     *
     * @param path Target file path, NUL-terminated.
     * @return -ENOTSUP for a CAPIO path in the memory variant, or CAPIO_TO_KERNEL otherwise
     * (including all calls in the FS variant).
     */
    static CPResult_t getxattr(const char *path);

    /**
     * @brief Handle lgetxattr(2); identical to getxattr() because CAPIO paths have no symlinks.
     *
     * @param path Target file path, NUL-terminated.
     * @return -ENOTSUP for a CAPIO path in the memory variant, or CAPIO_TO_KERNEL otherwise
     * (including all calls in the FS variant).
     */
    static CPResult_t lgetxattr(const char *path);

    /**
     * @brief Handle flistxattr(2).
     *
     * @param fd The file descriptor.
     * @return -ENOTSUP for a CAPIO file descriptor in the memory variant, or CAPIO_TO_KERNEL
     * otherwise (including all calls in the FS variant).
     */
    static CPResult_t flistxattr(int fd);

    /**
     * @brief Handle fgetxattr(2).
     *
     * In the memory variant, answers -ENODATA for "system.posix_acl_access" on CAPIO files (which
     * tools such as ls and cp query) and throws CapioUnimplementedException for any other extended
     * attribute on a CAPIO file. In the FS variant, always returns CAPIO_TO_KERNEL.
     *
     * @param fd The file descriptor.
     * @param name Name of the requested extended attribute.
     * @return -ENODATA for "system.posix_acl_access" on a CAPIO file in the memory variant, or
     * CAPIO_TO_KERNEL for non-CAPIO descriptors or in the FS variant.
     * @throws CapioUnimplementedException In the memory variant, when @p fd is a CAPIO file and
     * @p name is not "system.posix_acl_access".
     */
    static CPResult_t fgetxattr(int fd, std::string_view name);
};

#endif // CAPIO_POSIX_HANDLERS_CAPIO_METADATA_HPP
