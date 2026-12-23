#include "utils/client_requests.hpp"

#include <cstdarg>
#include <cstdio>

#include <sys/syscall.h>

#include "common/requests.hpp"

#include "calf/SyscallLogger.h"
#include "common/env.hpp"
#include "utils/path_resolver.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

ClientRequests::ClientRequests(const long tid)
    : _tid(tid), _responses(SHM_COMM_CHAN_NAME_RESP + std::to_string(tid), CAPIO_REQ_BUFF_CNT,
                            sizeof(off_t), get_capio_workflow_name()),
      _requests(SHM_COMM_CHAN_NAME, CAPIO_REQ_BUFF_CNT, CAPIO_REQ_MAX_SIZE,
                get_capio_workflow_name()) {}

void ClientRequests::send(const int code, const char *format, ...) {
    START_LOG(ThreadContext::currentTid(), "call(code=%d)", code);
    char req[CAPIO_REQ_MAX_SIZE];
    const int header = snprintf(req, sizeof(req), "%04d %ld", code, _tid);
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(req + header, sizeof(req) - header, format, arguments);
    va_end(arguments);
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
}

void ClientRequests::pathRequest(const int code, const std::string &arguments,
                                 const std::string_view path) {
    // what send() puts before the text of a part
    const size_t part_header = snprintf(nullptr, 0, "%04d %ld ", CAPIO_REQUEST_PATH_PART, _tid);
    const size_t header      = part_header + arguments.size();

    std::string_view rest = path;
    while (header + rest.size() >= CAPIO_REQ_MAX_SIZE) {
        const auto chunk = rest.substr(0, CAPIO_REQ_MAX_SIZE - part_header - 1);
        send(CAPIO_REQUEST_PATH_PART, " %.*s", static_cast<int>(chunk.size()), chunk.data());
        rest.remove_prefix(chunk.size());
    }
    send(code, " %s%.*s", arguments.c_str(), static_cast<int>(rest.size()), rest.data());
}

struct stat ClientRequests::readStat() {
    struct stat statbuf{};
    _responses.read(reinterpret_cast<off_t *>(&statbuf), sizeof(statbuf));
    return statbuf;
}

off64_t ClientRequests::access(const std::filesystem::path &path) {
    START_LOG(ThreadContext::currentTid(), "call(path=%s, tid=%ld)", path.c_str(), _tid);
    pathRequest(CAPIO_REQUEST_ACCESS, "", PathResolver::virtualPath(path));
    off64_t res;
    _responses.read(&res);
    return res;
}

void ClientRequests::clone(const long child_tid) {
    START_LOG(ThreadContext::currentTid(), "call(parent_tid=%ld, child_tid=%ld)", _tid, child_tid);
    send(CAPIO_REQUEST_CLONE, " %ld", child_tid);
}

void ClientRequests::close(const int fd, const long error) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%ld, tid=%ld, error=%ld)", fd, _tid, error);
    send(CAPIO_REQUEST_CLOSE, " %d %ld", fd, error);
}

off64_t ClientRequests::rename(const std::filesystem::path &old_path,
                               const std::filesystem::path &newpath, const bool new_is_capio) {
    START_LOG(ThreadContext::currentTid(), "call(tid=%ld, old_path=%s, new_path=%s)", _tid,
              old_path.c_str(), newpath.c_str());
    // Both names in one request, written one after the other with no separator (a path can contain
    // any character). The length of the old name, sent first, tells the server where it ends. As
    // in renameFs. A new name outside CAPIO_DIR is not sent: the file leaves the server.
    // TODO: write the file to its new name on the file system (#343)
    const auto old_name = PathResolver::virtualPath(old_path);
    const auto new_name = new_is_capio ? PathResolver::virtualPath(newpath) : std::string{};
    pathRequest(CAPIO_REQUEST_RENAME, std::to_string(old_name.size()) + " ", old_name + new_name);
    off64_t res;
    _responses.read(&res);
    return res;
}

void ClientRequests::renameFs(const std::filesystem::path &old_path, const bool old_is_capio,
                              const std::filesystem::path &new_path, const bool new_is_capio) {
    START_LOG(ThreadContext::currentTid(), "call(tid=%ld, old_path=%s, new_path=%s)", _tid,
              old_path.c_str(), new_path.c_str());
    // Both names go back to back. The length of the old name tells the server where it ends; a
    // separator would not work, since paths can contain spaces. A name outside CAPIO_DIR is not
    // sent: the server only needs to know that side is not CAPIO's.
    const auto old_name = old_is_capio ? PathResolver::virtualPath(old_path) : std::string{};
    const auto new_name = new_is_capio ? PathResolver::virtualPath(new_path) : std::string{};
    pathRequest(CAPIO_REQUEST_RENAME_FS,
                std::to_string(old_is_capio ? 1 : 0) + " " + std::to_string(new_is_capio ? 1 : 0) +
                    " " + std::to_string(old_name.size()) + " ",
                old_name + new_name);
}

off64_t ClientRequests::create(const int fd, const std::filesystem::path &path, const mode_t mode) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%ld, path=%s, tid=%ld, mode=%o)", fd,
              path.c_str(), _tid, mode);
    pathRequest(CAPIO_REQUEST_CREATE, std::to_string(fd) + " " + std::to_string(mode) + " ",
                PathResolver::virtualPath(path));
    off64_t res;
    _responses.read(&res);
    return res;
}

void ClientRequests::createFs(const std::filesystem::path &path, const int fd, const int produced) {
    START_LOG(ThreadContext::currentTid(), "call(path=%s, fd=%d, produced=%d, tid=%ld)",
              path.c_str(), fd, produced, _tid);
    // no reply
    pathRequest(CAPIO_REQUEST_CREATE_FS, std::to_string(fd) + " " + std::to_string(produced) + " ",
                PathResolver::virtualPath(path));
}

off64_t ClientRequests::createExclusive(const int fd, const std::filesystem::path &path,
                                        const mode_t mode) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%ld, path=%s, tid=%ld, mode=%o)", fd,
              path.c_str(), _tid, mode);
    pathRequest(CAPIO_REQUEST_CREATE_EXCLUSIVE,
                std::to_string(fd) + " " + std::to_string(mode) + " ",
                PathResolver::virtualPath(path));
    off64_t res;
    _responses.read(&res);
    return res;
}

void ClientRequests::dup(const int old_fd, const int new_fd) {
    START_LOG(ThreadContext::currentTid(), "call(old_fd=%ld, new_fd=%ld, tid)", old_fd, new_fd,
              _tid);
    send(CAPIO_REQUEST_DUP, " %d %d", old_fd, new_fd);
}

void ClientRequests::exitGroup() {
    START_LOG(ThreadContext::currentTid(), "call(tid=%ld)", _tid);
    send(CAPIO_REQUEST_EXIT_GROUP, "%s", "");
}

off64_t ClientRequests::getdents(const int fd, const off64_t count, bool is64bit) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%ld, count=%ld, is_64_bit=%s, tid=%ld)", fd,
              count, is64bit ? "true" : "false", _tid);
    // The offset is for the FS server, which reads the directory on the file system: the memory
    // server knows it already
    send(is64bit ? CAPIO_REQUEST_GETDENTS64 : CAPIO_REQUEST_GETDENTS, " %d %ld %ld", fd, count,
         fd_table->offset(fd));
    off64_t res;
    _responses.read(&res);
    return res;
}

void ClientRequests::handshake(const long pid, const std::string &app_name, const bool wait) {
    START_LOG(ThreadContext::currentTid(), "call(tid=%ld, pid=%ld, app_name=%s)", _tid, pid,
              app_name.c_str());
    // An FS client also sends its real CAPIO_DIR, where its files are: the directory the server
    // streams through, if it was started without -r
    const char variant = MEMORY_MODE(CAPIO_VARIANT_MEMORY) FS_MODE(CAPIO_VARIANT_FS);
    // What this client is, for the monitor: a library that embeds it defines CAPIO_CLIENT_KIND
#ifdef CAPIO_CLIENT_KIND
    const std::string kind = CAPIO_CLIENT_KIND;
#else
    const std::string kind =
        MEMORY_MODE(CAPIO_CLIENT_KIND_POSIX_MEMORY) FS_MODE(CAPIO_CLIENT_KIND_POSIX_FS);
#endif
    pathRequest(CAPIO_REQUEST_HANDSHAKE_NAMED,
                std::to_string(pid) + " " + app_name + " " + (wait ? "1" : "0") + " " + variant +
                    ":" + kind + " ",
                MEMORY_MODE("") FS_MODE(PathResolver::capioDir().native()));

    // Every handshake waits for the server, so the server must be running before a client starts.
    // The answer is 1, or CAPIO_REPLY_VARIANT_REFUSED if the workflow uses the other library: the
    // two cannot be mixed yet.
    // TODO: drop the refusal once the two variants work together in one workflow (#337)
    off64_t res;
    _responses.read(&res);
    if (res == CAPIO_REPLY_VARIANT_REFUSED) {
        const auto &message = MEMORY_MODE(CAPIO_REFUSED_MEMORY_CLIENT_MESSAGE)
            FS_MODE(CAPIO_REFUSED_FS_CLIENT_MESSAGE);
        syscall_no_intercept(SYS_write, STDERR_FILENO, message, sizeof(message) - 1);
        syscall_no_intercept(SYS_exit_group, EXIT_FAILURE);
    }
    if (res == CAPIO_REPLY_ROOT_REFUSED) {
        syscall_no_intercept(SYS_write, STDERR_FILENO, CAPIO_REFUSED_ROOT_CLIENT_MESSAGE,
                             sizeof(CAPIO_REFUSED_ROOT_CLIENT_MESSAGE) - 1);
        syscall_no_intercept(SYS_exit_group, EXIT_FAILURE);
    }
}

off64_t ClientRequests::setattr(const int fd, const std::filesystem::path &path, const mode_t mode,
                                const uid_t uid, const gid_t gid) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, path=%s, mode=%o, uid=%u, gid=%u, tid=%ld)",
              fd, path.c_str(), mode, uid, gid, _tid);
    pathRequest(CAPIO_REQUEST_SETATTR,
                std::to_string(fd) + " " + std::to_string(mode) + " " + std::to_string(uid) + " " +
                    std::to_string(gid) + " ",
                fd < 0 ? PathResolver::virtualPath(path) : std::string{});
    off64_t res;
    _responses.read(&res);
    return res;
}

struct stat ClientRequests::fstat(const int fd) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%ld, tid=%ld)", fd, _tid);
    send(CAPIO_REQUEST_FSTAT, " %d", fd);
    return readStat();
}

off64_t ClientRequests::mkdir(const std::filesystem::path &path, const mode_t mode) {
    START_LOG(ThreadContext::currentTid(), "call(path=%s, tid=%ld, mode=%o)", path.c_str(), _tid,
              mode);
    pathRequest(CAPIO_REQUEST_MKDIR, std::to_string(mode) + " ", PathResolver::virtualPath(path));
    off64_t res;
    _responses.read(&res);
    return res;
}

off64_t ClientRequests::open(const int fd, const std::filesystem::path &path) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%ld, path=%s, tid=%ld)", fd, path.c_str(),
              _tid);
    pathRequest(CAPIO_REQUEST_OPEN, std::to_string(fd) + " ", PathResolver::virtualPath(path));
    off64_t res;
    _responses.read(&res);
    return res;
}

off64_t ClientRequests::copyFileRange(const int fd_in, const int fd_out, const off64_t offset_in,
                                      const off64_t offset_out, const off64_t count) {
    START_LOG(ThreadContext::currentTid(),
              "call(fd_in=%d, fd_out=%d, offset_in=%ld, offset_out=%ld, count=%ld, tid=%ld)", fd_in,
              fd_out, offset_in, offset_out, count, _tid);
    send(CAPIO_REQUEST_COPY_FILE_RANGE, " %d %d %ld %ld %ld", fd_in, fd_out, offset_in, offset_out,
         count);
    off64_t res;
    _responses.read(&res);
    LOG("Response to request is %ld", res);
    return res;
}

bool ClientRequests::openFs(const std::filesystem::path &path) {
    START_LOG(ThreadContext::currentTid(), "call(path=%s, tid=%ld)", path.c_str(), _tid);
    pathRequest(CAPIO_REQUEST_OPEN_FS, "", PathResolver::virtualPath(path));
    off64_t res;
    _responses.read(&res);
    return res != 0;
}

off64_t ClientRequests::read(const int fd, const off64_t count) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%ld, count=%ld, tid=%ld)", fd, count, _tid);
    send(CAPIO_REQUEST_READ, " %d %ld", fd, count);
    off64_t res;
    _responses.read(&res);
    LOG("Response to request is %ld", res);
    return res;
}

off64_t ClientRequests::seekData(const int fd, const off64_t offset) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%ld, offset=%ld, tid=%ld)", fd, offset, _tid);
    send(CAPIO_REQUEST_SEEK_DATA, " %d %ld", fd, offset);
    off64_t res;
    _responses.read(&res);
    return res;
}

off64_t ClientRequests::seekEnd(const int fd) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%ld, tid=%ld)", fd, _tid);
    send(CAPIO_REQUEST_SEEK_END, " %d", fd);
    return readStat().st_size; // the server answers as to a stat
}

off64_t ClientRequests::seekHole(const int fd, const off64_t offset) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%ld, offset=%ld, tid=%ld)", fd, offset, _tid);
    send(CAPIO_REQUEST_SEEK_HOLE, " %d %ld", fd, offset);
    off64_t res;
    _responses.read(&res);
    return res;
}

off64_t ClientRequests::seek(const int fd, const off64_t offset) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%ld, offset=%ld, tid=%ld)", fd, offset, _tid);
    send(CAPIO_REQUEST_SEEK, " %d %ld", fd, offset);
    off64_t res;
    _responses.read(&res);
    return res;
}

struct stat ClientRequests::stat(const std::filesystem::path &path) {
    START_LOG(ThreadContext::currentTid(), "call(path=%s, tid=%ld)", path.c_str(), _tid);
    pathRequest(CAPIO_REQUEST_STAT, "", PathResolver::virtualPath(path));
    return readStat();
}

off64_t ClientRequests::unlink(const std::filesystem::path &path) {
    START_LOG(ThreadContext::currentTid(), "call(path=%s, tid=%ld)", path.c_str(), _tid);
    pathRequest(CAPIO_REQUEST_UNLINK, "", PathResolver::virtualPath(path));
    off64_t res;
    _responses.read(&res);
    return res;
}

off64_t ClientRequests::rmdir(const std::filesystem::path &dir_path) {
    START_LOG(ThreadContext::currentTid(), "call(dir_path=%s, tid=%ld)", dir_path.c_str(), _tid);
    pathRequest(CAPIO_REQUEST_RMDIR, "", PathResolver::virtualPath(dir_path));
    off64_t res;
    _responses.read(&res);
    return res;
}

void ClientRequests::write(const int fd, const off64_t count) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%ld, count=%ld, tid=%ld)", fd, count, _tid);
    send(CAPIO_REQUEST_WRITE, " %d %ld", fd, count);
}

off64_t ClientRequests::consentToProceed(const std::filesystem::path &path,
                                         const std::string &source_func) {
    START_LOG(ThreadContext::currentTid(), "call(path=%s, tid=%ld, source_func=%s)", path.c_str(),
              _tid, source_func.c_str());
    pathRequest(CAPIO_REQUEST_CONSENT, "", PathResolver::virtualPath(path));
    off64_t res;
    _responses.read(&res);
    LOG("Obtained from server %ld", res);
    return res;
}

off64_t ClientRequests::readFs(const int fd, const off64_t end_of_read) {
    START_LOG(ThreadContext::currentTid(), "call(fd=%d, end_of_read=%ld, tid=%ld)", fd, end_of_read,
              _tid);
    send(CAPIO_REQUEST_READ_FS, " %d %ld", fd, end_of_read);
    off64_t res;
    _responses.read(&res);
    LOG("Response to request is %ld", res);
    return res;
}
