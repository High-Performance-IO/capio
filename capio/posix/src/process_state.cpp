#include "utils/process_state.hpp"

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#include <fcntl.h>
#include <unistd.h>

#include <libsyscall_intercept_hook_point.h>
#include <sys/syscall.h>

#include "calf/SyscallLogger.h"
#include "common/constants.hpp"
#include "common/syscall.hpp"
#include "utils/client_requests.hpp"
#include "utils/thread_context.hpp"

ProcessState::ProcessState(const long tid)
    : _fdTable(tid < 0 ? FileDescriptorTable() : FileDescriptorTable(tid)) {
    const auto mask = static_cast<mode_t>(syscall_no_intercept(SYS_umask, 0));
    syscall_no_intercept(SYS_umask, mask);
    _umask = mask;

    const std::unique_ptr<char[]> buf(new char[PATH_MAX]);
    syscall_no_intercept(SYS_getcwd, buf.get(), PATH_MAX);
    _currentDir = buf.get();
}

FileDescriptorTable &ProcessState::getFdTable() { return _fdTable; }

const char *ProcessState::appName() {
    // A copy: the program may change its environment, and the string of getenv with it. Never
    // destroyed: system calls are handled also after the static objects are gone
    static const std::string &app_name = *new std::string([] {
        const char *value = std::getenv("CAPIO_APP_NAME");
        return value != nullptr ? value : CAPIO_DEFAULT_APP_NAME;
    }());
    return app_name.c_str();
}

void ProcessState::announceInheritedDescriptorsFs() {
    START_LOG(ThreadContext::currentTid(), "call()");
    for (const int fd : fd_table->fds()) {
        // Another object is not a file: it has no path for the server
        if (const auto path = fd_table->findPath(fd)) {
            client_requests->createFs(*path, fd, CAPIO_FS_NOT_PRODUCED);
        }
    }
}

const std::filesystem::path &ProcessState::currentDir() const { return _currentDir; }

void ProcessState::setCurrentDir(const std::filesystem::path &cwd) { _currentDir = cwd; }

long ProcessState::flushFd(const int fd) const {
    // Only a file written has something to flush
    if (!_fdTable.isFile(fd) || (_fdTable.flags(fd) & O_ACCMODE) == O_RDONLY) {
        return 0;
    }
    long res = syscall_no_intercept(SYS_dup, fd);
    res = res >= 0 ? syscall_no_intercept(SYS_close, res) : syscall_no_intercept(SYS_fdatasync, fd);
    return res < 0 && res != -EINTR ? -res : 0; // EINTR: the copy is closed anyway
}

mode_t ProcessState::applyUmask(const mode_t mode) const { return mode & 07777 & ~_umask; }

void ProcessState::setUmask(const mode_t mask) { _umask = mask & 0777; }
