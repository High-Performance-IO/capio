/**
 * @file path_resolver.cpp
 * @brief Implementation of `PathResolver`.
 */
#include "utils/path_resolver.hpp"

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <memory>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "calf/SyscallLogger.h"
#include "common/path.hpp"
#include "common/syscall.hpp"
#include "utils/kernel.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

const std::filesystem::path &PathResolver::capioDir() {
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

bool PathResolver::isPrefix(const std::filesystem::path &path_1,
                            const std::filesystem::path &path_2) {
    const auto relpath = path_2.lexically_relative(path_1);
    // A first component "..": outside. A name that only starts with "..", as "..f", is inside
    return !relpath.empty() && *relpath.begin() != "..";
}

bool PathResolver::isCapioDir(const std::filesystem::path &path) {
    START_LOG(ThreadContext::currentTid(), "call(path_to_check=%s)", path.c_str());

    const auto res = capioDir().compare(path) == 0;
    LOG("isCapioDir: %s", res ? "yes" : "no");
    return res;
}

bool PathResolver::isCapioPath(const std::filesystem::path &path) {
    START_LOG(ThreadContext::currentTid(), "call(path_to_check=%s)", path.c_str());

    // check if path begins with CAPIO_DIR
    const auto res = isPrefix(capioDir(), path);
    LOG("isCapioPath: %s", res ? "yes" : "no");
    return res;
}

std::string PathResolver::virtualPath(const std::filesystem::path &path) {
    return virtual_path(path, capioDir()).native();
}

std::filesystem::path PathResolver::normalPath(const std::filesystem::path &path) {
    auto normal = path.lexically_normal().native();
    while (normal.size() > 1 && normal.back() == '/') {
        normal.pop_back();
    }
    return {normal};
}

bool PathResolver::isDirectory(const int dirfd) {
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

std::filesystem::path PathResolver::posixRealpath(const std::filesystem::path &pathname) {
    START_LOG(ThreadContext::currentTid(), "call(path=%s)", pathname.c_str());
    // Relative paths start from CAPIO's working directory, which differs from the kernel's after
    // a chdir into a CAPIO directory. CAPIO paths have no symlinks, so they are resolved
    // lexically; the kernel resolves symlinks outside CAPIO_DIR, including when a suffix under
    // CAPIO_DIR does not exist yet on disk.
    const std::filesystem::path joined =
        pathname.is_absolute() ? pathname : process_state->currentDir() / pathname;
    const std::filesystem::path absolute = normalPath(joined);
    if (isCapioPath(absolute)) {
        LOG("Computed CAPIO path = %s", absolute.c_str());
        return absolute;
    }

    // Walk up the non-normalized path so ".." after a symlink is resolved against its target.
    std::filesystem::path prefix = joined;
    std::filesystem::path suffix;
    while (!prefix.empty()) {
        if (prefix.filename() == ".") {
            prefix = prefix.parent_path();
            continue;
        }
        const std::unique_ptr<char, decltype(&free)> real_path(
            capio_realpath(prefix.c_str(), nullptr), &free);
        if (real_path != nullptr) {
            const std::filesystem::path resolved =
                suffix.empty() ? normalPath(real_path.get())
                               : normalPath(std::filesystem::path(real_path.get()) / suffix);
            if (suffix.empty() || isCapioPath(resolved)) {
                LOG("Computed realpath = %s", resolved.c_str());
                return resolved;
            }
            break;
        }
        if ((errno != ENOENT && errno != ENOTDIR) || prefix == prefix.root_path()) {
            break;
        }
        suffix = suffix.empty() ? prefix.filename() : prefix.filename() / suffix;
        prefix = prefix.parent_path();
    }

    LOG("realpath of %s failed: %s", absolute.c_str(), strerror(errno));
    // An absolute path is returned as it is, a relative one that does not resolve is not.
    return pathname.is_absolute() ? absolute : std::filesystem::path{};
}

std::filesystem::path PathResolver::absolute(const std::filesystem::path &path) {
    return path.is_absolute() ? normalPath(path) : posixRealpath(path);
}

std::filesystem::path PathResolver::dirPath(const int dirfd) {
    START_LOG(ThreadContext::currentTid(), "call(dirfd=%d)", dirfd);

    if (dirfd == AT_FDCWD) {
        LOG("Returning current CWD");
        return process_state->currentDir();
    }

    if (!isDirectory(dirfd)) {
        return {};
    }

    if (const auto path = fd_table->findPath(dirfd)) {
        LOG("dirfd %d points to path %s", dirfd, path->c_str());
        return *path;
    }

    char proclnk[128];
    char dir_pathname[PATH_MAX + 1]{}; // readlink does not terminate it
    sprintf(proclnk, "/proc/self/fd/%d", dirfd);
    if (Kernel::readlinkAt(AT_FDCWD, proclnk, dir_pathname, PATH_MAX) < 0) {
        LOG("failed to readlink\n");
        return {};
    }
    LOG("dirfd %d points to path %s", dirfd, dir_pathname);
    return {dir_pathname};
}
