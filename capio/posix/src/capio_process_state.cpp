#include "utils/capio_process_state.hpp"

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <memory>

#include <fcntl.h>
#include <unistd.h>

#include <libsyscall_intercept_hook_point.h>
#include <sys/syscall.h>

#include "calf/SyscallLogger.h"
#include "common/constants.hpp"
#include "common/path.hpp"
#include "common/syscall.hpp"
#include "utils/client_requests.hpp"
#include "utils/thread_context.hpp"

CapioProcessState::CapioProcessState(const long tid)
    : _fdTable(tid < 0 ? FileDescriptorTable() : FileDescriptorTable(tid)) {
    const auto mask = static_cast<mode_t>(syscall_no_intercept(SYS_umask, 0));
    syscall_no_intercept(SYS_umask, mask);
    _umask = mask;

    const std::unique_ptr<char[]> buf(new char[PATH_MAX]);
    syscall_no_intercept(SYS_getcwd, buf.get(), PATH_MAX);
    _currentDir = buf.get();

    process_state = this;
    fd_table      = &_fdTable;
}

CapioProcessState::~CapioProcessState() {
    if (fd_table == &_fdTable) {
        fd_table = nullptr;
    }
    if (process_state == this) {
        process_state = nullptr;
    }
}

const std::filesystem::path &CapioProcessState::capioDir() {
    // Never destroyed: the hook still needs it for the system calls made while the process exits,
    // after the static objects are gone
    static const std::filesystem::path &capio_dir = *new std::filesystem::path([] {
        const char *value = std::getenv("CAPIO_DIR");
        if (value == nullptr) {
            return std::filesystem::path{};
        }
        const auto buf = std::unique_ptr<char[]>(new char[PATH_MAX]);
        std::filesystem::path dir;
        if (capio_realpath(value, buf.get()) != nullptr) {
            dir = buf.get();
        } else {
            FS_MODE({
                START_LOG(ThreadContext::currentTid(), "call()");
                ERR_EXIT("CAPIO_DIR %s does not exist: file system streaming needs it", value);
            })
            dir = std::filesystem::absolute(value).lexically_normal();
            if (!dir.has_filename() && dir != dir.root_path()) {
                dir = dir.parent_path(); // no trailing slash
            }
        }
        if (is_forbidden_path(dir.c_str())) {
            START_LOG(ThreadContext::currentTid(), "call()");
            ERR_EXIT("CAPIO_DIR %s is in forbidden path", dir.c_str());
        }
        return dir;
    }());
    return capio_dir;
}

const char *CapioProcessState::appName() {
    static const char *capio_app_name = std::getenv("CAPIO_APP_NAME");

    if (capio_app_name == nullptr) {
        return CAPIO_DEFAULT_APP_NAME;
    }
    return capio_app_name;
}

bool CapioProcessState::isPrefix(const std::filesystem::path &path_1,
                                 const std::filesystem::path &path_2) {
    const auto relpath = path_2.lexically_relative(path_1);
    // A first component "..": outside. A name that only starts with "..", as "..f", is inside
    return !relpath.empty() && *relpath.begin() != "..";
}

bool CapioProcessState::isCapioDir(const std::filesystem::path &path) {
    START_LOG(ThreadContext::currentTid(), "call(path_to_check=%s)", path.c_str());

    const auto res = capioDir().compare(path) == 0;
    LOG("isCapioDir: %s", res ? "yes" : "no");
    return res;
}

bool CapioProcessState::isCapioPath(const std::filesystem::path &path) {
    START_LOG(ThreadContext::currentTid(), "call(path_to_check=%s)", path.c_str());

    // check if path begins with CAPIO_DIR
    const auto res = isPrefix(capioDir(), path);
    LOG("isCapioPath: %s", res ? "yes" : "no");
    return res;
}

std::string CapioProcessState::virtualPath(const std::filesystem::path &path) {
    const auto relative = path.lexically_relative(capioDir());
    return relative == "." ? "/" : "/" + relative.native();
}

std::filesystem::path CapioProcessState::normalPath(const std::filesystem::path &path) {
    auto normal = path.lexically_normal().native();
    while (normal.size() > 1 && normal.back() == '/') {
        normal.pop_back();
    }
    return {normal};
}

bool CapioProcessState::isDirectory(const int dirfd) {
    START_LOG(ThreadContext::currentTid(), "call(dirfd=%d)", dirfd);

    struct stat path_stat{};
    const int tmp = fstat(dirfd, &path_stat);
    if (tmp != 0) {
        LOG("Error at isDirectory(dirfd=%d) -> %d: %d (%s)", dirfd, tmp, errno,
            std::strerror(errno));
        return false;
    }
    return S_ISDIR(path_stat.st_mode);
}

void CapioProcessState::announceInheritedDescriptorsFs() {
    START_LOG(ThreadContext::currentTid(), "call()");
    for (const int fd : fd_table->fds()) {
        client_requests->createFs(fd_table->path(fd), fd, CAPIO_FS_NOT_PRODUCED);
    }
}

const std::filesystem::path &CapioProcessState::currentDir() const { return _currentDir; }

void CapioProcessState::setCurrentDir(const std::filesystem::path &cwd) { _currentDir = cwd; }

std::filesystem::path
CapioProcessState::posixRealpath(const std::filesystem::path &pathname) const {
    START_LOG(ThreadContext::currentTid(), "call(path=%s)", pathname.c_str());
    // Relative paths start from CAPIO's working directory, which differs from the kernel's after
    // a chdir into a CAPIO directory. CAPIO paths have no symlinks, so they are resolved
    // lexically; the kernel resolves the others.
    // TODO: support symlinks: a path that reaches the CAPIO directory through one, or through
    //  ".." after one, is not recognised as a CAPIO path.
    const std::filesystem::path absolute =
        normalPath(pathname.is_absolute() ? pathname : _currentDir / pathname);
    if (isCapioPath(absolute)) {
        LOG("Computed CAPIO path = %s", absolute.c_str());
        return absolute;
    }

    const std::unique_ptr<char, decltype(&free)> real_path(
        capio_realpath(absolute.c_str(), nullptr), &free);
    if (real_path == nullptr) {
        LOG("realpath of %s failed: %s", absolute.c_str(), strerror(errno));
        // An absolute path is returned as it is, a relative one that does not resolve is not.
        return pathname.is_absolute() ? absolute : std::filesystem::path{};
    }
    LOG("Computed realpath = %s", real_path.get());
    return {real_path.get()};
}

std::filesystem::path CapioProcessState::absolute(const std::filesystem::path &path) const {
    return path.is_absolute() ? normalPath(path) : posixRealpath(path);
}

std::filesystem::path CapioProcessState::dirPath(const int dirfd) const {
    START_LOG(ThreadContext::currentTid(), "call(dirfd=%d)", dirfd);

    if (dirfd == AT_FDCWD) {
        LOG("Returning current CWD");
        return _currentDir;
    }

    if (const auto path = _fdTable.findPath(dirfd)) {
        LOG("dirfd %d points to path %s", dirfd, path->c_str());
        return *path;
    }

    char proclnk[128];
    char dir_pathname[PATH_MAX + 1]{}; // readlink does not terminate it
    sprintf(proclnk, "/proc/self/fd/%d", dirfd);
    if (syscall_no_intercept(SYS_readlinkat, AT_FDCWD, proclnk, dir_pathname, PATH_MAX) < 0) {
        LOG("failed to readlink\n");
        return {};
    }
    LOG("dirfd %d points to path %s", dirfd, dir_pathname);
    return {dir_pathname};
}

long CapioProcessState::flushFd(const int fd) const {
    if ((_fdTable.flags(fd) & O_ACCMODE) == O_RDONLY) {
        return 0;
    }
    long res = syscall_no_intercept(SYS_dup, fd);
    res = res >= 0 ? syscall_no_intercept(SYS_close, res) : syscall_no_intercept(SYS_fdatasync, fd);
    return res < 0 && res != -EINTR ? -res : 0; // EINTR: the copy is closed anyway
}

mode_t CapioProcessState::creationMode(const mode_t mode) const { return mode & 07777 & ~_umask; }

void CapioProcessState::setUmask(const mode_t mask) { _umask = mask & 0777; }
