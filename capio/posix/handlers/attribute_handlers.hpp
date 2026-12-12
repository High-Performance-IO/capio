#ifndef CAPIO_POSIX_HANDLERS_ATTRIBUTE_HANDLERS_HPP
#define CAPIO_POSIX_HANDLERS_ATTRIBUTE_HANDLERS_HPP

#include <string_view>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>

#include "utils/types.hpp"

#include <filesystem>

class AttributeHandlers {
  public:
    /*
     * Extended attributes. In the FS variant the files are real, and the kernel answers without
     * waiting for a commit, as an attribute does not depend on the data. The memory variant does
     * not keep attributes: a CAPIO file has none (ENOTSUP, which tools such as ls and cp take as
     * "no attributes"), and any other file goes to the kernel.
     */

    /*
     * chmod, fchmodat, chown and fchownat: they set @p mode, @p uid and @p gid, of which those
     * equal to CAPIO_ATTRIBUTE_UNCHANGED are left as they are. With AT_EMPTY_PATH and an empty
     * path, the target is dirfd itself. A path that is not a CAPIO one goes to the kernel.
     *
     * In the FS variant the file is on the file system, so the kernel runs the call, once the file
     * is there. The memory variant tells the server, which keeps them and reports them to stat. It
     * does not check them: every call on a CAPIO file is allowed.
     */
    static CPResult_t capio_change_metadata(int dirfd, const char *pathname, int flags, long tid,
                                            const mode_t mode, const uid_t uid, const gid_t gid);

    static CPResult_t capio_fchmod(const int fd, const mode_t mode);

    static CPResult_t capio_fchown(const int fd, const uid_t uid, const gid_t gid);

#if defined(SYS_getxattr)
    static CPResult_t capio_getxattr([[maybe_unused]] const char *path);
#endif

#if defined(SYS_lgetxattr)
    static CPResult_t capio_lgetxattr([[maybe_unused]] const char *path);
#endif

#if defined(SYS_flistxattr)
    static CPResult_t capio_flistxattr([[maybe_unused]] const int fd);
#endif

#if defined(SYS_fgetxattr)
    static CPResult_t capio_fgetxattr([[maybe_unused]] const int fd,
                                      [[maybe_unused]] const std::string_view name);
#endif
};

#endif
