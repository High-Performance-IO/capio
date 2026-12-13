#include "handlers/capio_server_channel.hpp"

#include <sys/syscall.h>

#include "common/requests.hpp"

#include "calf/SyscallLogger.h"
#include "utils/env.hpp"
#include "utils/filesystem.hpp"
#include "utils/tid.hpp"

CapioServerChannel::CapioServerChannel(const long tid)
    : _tid(tid), _responses(SHM_COMM_CHAN_NAME_RESP + std::to_string(tid), CAPIO_REQ_BUFF_CNT,
                            sizeof(off_t), get_capio_workflow_name()),
      _requests(SHM_COMM_CHAN_NAME, CAPIO_REQ_BUFF_CNT, CAPIO_REQ_MAX_SIZE,
                get_capio_workflow_name()) {}

void CapioServerChannel::pathRequest(const int code, const std::string &arguments,
                                     const std::string_view path) {
    char req[CAPIO_REQ_MAX_SIZE];
    const size_t part_header =
        snprintf(req, sizeof(req), "%04d %ld ", CAPIO_REQUEST_PATH_PART, _tid);
    const size_t header = part_header + arguments.size();

    std::string_view rest = path;
    while (header + rest.size() >= sizeof(req)) {
        const auto chunk = rest.substr(0, sizeof(req) - part_header - 1);
        snprintf(req, sizeof(req), "%04d %ld %.*s", CAPIO_REQUEST_PATH_PART, _tid,
                 static_cast<int>(chunk.size()), chunk.data());
        _requests.write(req, CAPIO_REQ_MAX_SIZE);
        rest.remove_prefix(chunk.size());
    }
    snprintf(req, sizeof(req), "%04d %ld %s%.*s", code, _tid, arguments.c_str(),
             static_cast<int>(rest.size()), rest.data());
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
}

struct stat CapioServerChannel::readStat() {
    struct stat statbuf{};
    _responses.read(reinterpret_cast<off_t *>(&statbuf), sizeof(statbuf));
    return statbuf;
}

off64_t CapioServerChannel::access(const std::filesystem::path &path) {
    START_LOG(capio_tid(), "call(path=%s, tid=%ld)", path.c_str(), _tid);
    pathRequest(CAPIO_REQUEST_ACCESS, "", capio_virtual_path(path));
    off64_t res;
    _responses.read(&res);
    return res;
}

void CapioServerChannel::clone(const long child_tid) {
    START_LOG(capio_tid(), "call(parent_tid=%ld, child_tid=%ld)", _tid, child_tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d  %ld %ld", CAPIO_REQUEST_CLONE, _tid, child_tid);
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
}

void CapioServerChannel::close(const int fd, const long error) {
    START_LOG(capio_tid(), "call(fd=%ld, tid=%ld, error=%ld)", fd, _tid, error);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_CLOSE, _tid, fd, error);
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
}

off64_t CapioServerChannel::rename(const std::filesystem::path &old_path,
                                   const std::filesystem::path &newpath, const bool new_is_capio) {
    START_LOG(capio_tid(), "call(tid=%ld, old_path=%s, new_path=%s)", _tid, old_path.c_str(),
              newpath.c_str());
    // Both names in one request, written one after the other with no separator (a path can contain
    // any character). The length of the old name, sent first, tells the server where it ends. As
    // in renameFs. A new name outside CAPIO_DIR is not sent: the file leaves the server.
    // TODO: write the file to its new name on the file system (#343)
    const auto old_name = capio_virtual_path(old_path);
    const auto new_name = new_is_capio ? capio_virtual_path(newpath) : std::string{};
    pathRequest(CAPIO_REQUEST_RENAME, std::to_string(old_name.size()) + " ", old_name + new_name);
    off64_t res;
    _responses.read(&res);
    return res;
}

void CapioServerChannel::renameFs(const std::filesystem::path &old_path, const bool old_is_capio,
                                  const std::filesystem::path &new_path, const bool new_is_capio) {
    START_LOG(capio_tid(), "call(tid=%ld, old_path=%s, new_path=%s)", _tid, old_path.c_str(),
              new_path.c_str());
    // Both names go back to back. The length of the old name tells the server where it ends; a
    // separator would not work, since paths can contain spaces. A name outside CAPIO_DIR is not
    // sent: the server only needs to know that side is not CAPIO's.
    const auto old_name = old_is_capio ? capio_virtual_path(old_path) : std::string{};
    const auto new_name = new_is_capio ? capio_virtual_path(new_path) : std::string{};
    pathRequest(CAPIO_REQUEST_RENAME_FS,
                std::to_string(old_is_capio ? 1 : 0) + " " + std::to_string(new_is_capio ? 1 : 0) +
                    " " + std::to_string(old_name.size()) + " ",
                old_name + new_name);
}

off64_t CapioServerChannel::create(const int fd, const std::filesystem::path &path,
                                   const mode_t mode) {
    START_LOG(capio_tid(), "call(fd=%ld, path=%s, tid=%ld, mode=%o)", fd, path.c_str(), _tid, mode);
    pathRequest(CAPIO_REQUEST_CREATE, std::to_string(fd) + " " + std::to_string(mode) + " ",
                capio_virtual_path(path));
    off64_t res;
    _responses.read(&res);
    return res;
}

void CapioServerChannel::createFs(const std::filesystem::path &path, const int fd,
                                  const int produced) {
    START_LOG(capio_tid(), "call(path=%s, fd=%d, produced=%d, tid=%ld)", path.c_str(), fd, produced,
              _tid);
    // no reply
    pathRequest(CAPIO_REQUEST_CREATE_FS, std::to_string(fd) + " " + std::to_string(produced) + " ",
                capio_virtual_path(path));
}

off64_t CapioServerChannel::createExclusive(const int fd, const std::filesystem::path &path,
                                            const mode_t mode) {
    START_LOG(capio_tid(), "call(fd=%ld, path=%s, tid=%ld, mode=%o)", fd, path.c_str(), _tid, mode);
    pathRequest(CAPIO_REQUEST_CREATE_EXCLUSIVE,
                std::to_string(fd) + " " + std::to_string(mode) + " ", capio_virtual_path(path));
    off64_t res;
    _responses.read(&res);
    return res;
}

void CapioServerChannel::dup(const int old_fd, const int new_fd) {
    START_LOG(capio_tid(), "call(old_fd=%ld, new_fd=%ld, tid)", old_fd, new_fd, _tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %d", CAPIO_REQUEST_DUP, _tid, old_fd, new_fd);
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
}

void CapioServerChannel::exitGroup() {
    START_LOG(capio_tid(), "call(tid=%ld)", _tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld", CAPIO_REQUEST_EXIT_GROUP, _tid);
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
}

off64_t CapioServerChannel::getdents(const int fd, const off64_t count, bool is64bit) {
    START_LOG(capio_tid(), "call(fd=%ld, count=%ld, is_64_bit=%s, tid=%ld)", fd, count,
              is64bit ? "true" : "false", _tid);
    char req[CAPIO_REQ_MAX_SIZE];
    // The offset is for the FS server, which reads the directory on the file system: the memory
    // server knows it already
    sprintf(req, "%04d %ld %d %ld %ld", is64bit ? CAPIO_REQUEST_GETDENTS64 : CAPIO_REQUEST_GETDENTS,
            _tid, fd, count, fd_table->offset(fd));
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    _responses.read(&res);
    return res;
}

void CapioServerChannel::handshake(const long pid, const std::string &app_name, const bool wait) {
    START_LOG(capio_tid(), "call(tid=%ld, pid=%ld, app_name=%s)", _tid, pid, app_name.c_str());
    // An FS client also sends its real CAPIO_DIR, where its files are: the directory the server
    // streams through, if it was started without -r
    const char variant = MEMORY_MODE(CAPIO_VARIANT_MEMORY) FS_MODE(CAPIO_VARIANT_FS);
    pathRequest(CAPIO_REQUEST_HANDSHAKE_NAMED,
                std::to_string(pid) + " " + app_name + " " + (wait ? "1" : "0") + " " + variant +
                    " ",
                MEMORY_MODE("") FS_MODE(get_capio_dir().native()));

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

off64_t CapioServerChannel::setattr(const int fd, const std::filesystem::path &path,
                                    const mode_t mode, const uid_t uid, const gid_t gid) {
    START_LOG(capio_tid(), "call(fd=%d, path=%s, mode=%o, uid=%u, gid=%u, tid=%ld)", fd,
              path.c_str(), mode, uid, gid, _tid);
    pathRequest(CAPIO_REQUEST_SETATTR,
                std::to_string(fd) + " " + std::to_string(mode) + " " + std::to_string(uid) + " " +
                    std::to_string(gid) + " ",
                fd < 0 ? capio_virtual_path(path) : std::string{});
    off64_t res;
    _responses.read(&res);
    return res;
}

struct stat CapioServerChannel::fstat(const int fd) {
    START_LOG(capio_tid(), "call(fd=%ld, tid=%ld)", fd, _tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d", CAPIO_REQUEST_FSTAT, _tid, fd);
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
    return readStat();
}

off64_t CapioServerChannel::mkdir(const std::filesystem::path &path, const mode_t mode) {
    START_LOG(capio_tid(), "call(path=%s, tid=%ld, mode=%o)", path.c_str(), _tid, mode);
    pathRequest(CAPIO_REQUEST_MKDIR, std::to_string(mode) + " ", capio_virtual_path(path));
    off64_t res;
    _responses.read(&res);
    return res;
}

off64_t CapioServerChannel::open(const int fd, const std::filesystem::path &path) {
    START_LOG(capio_tid(), "call(fd=%ld, path=%s, tid=%ld)", fd, path.c_str(), _tid);
    pathRequest(CAPIO_REQUEST_OPEN, std::to_string(fd) + " ", capio_virtual_path(path));
    off64_t res;
    _responses.read(&res);
    return res;
}

off64_t CapioServerChannel::copyFileRange(const int fd_in, const int fd_out,
                                          const off64_t offset_in, const off64_t offset_out,
                                          const off64_t count) {
    START_LOG(capio_tid(),
              "call(fd_in=%d, fd_out=%d, offset_in=%ld, offset_out=%ld, count=%ld, tid=%ld)", fd_in,
              fd_out, offset_in, offset_out, count, _tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %d %ld %ld %ld", CAPIO_REQUEST_COPY_FILE_RANGE, _tid, fd_in, fd_out,
            offset_in, offset_out, count);
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    _responses.read(&res);
    LOG("Response to request is %ld", res);
    return res;
}

bool CapioServerChannel::openFs(const std::filesystem::path &path) {
    START_LOG(capio_tid(), "call(path=%s, tid=%ld)", path.c_str(), _tid);
    pathRequest(CAPIO_REQUEST_OPEN_FS, "", capio_virtual_path(path));
    off64_t res;
    _responses.read(&res);
    return res != 0;
}

off64_t CapioServerChannel::read(const int fd, const off64_t count) {
    START_LOG(capio_tid(), "call(fd=%ld, count=%ld, tid=%ld)", fd, count, _tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_READ, _tid, fd, count);
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    _responses.read(&res);
    LOG("Response to request is %ld", res);
    return res;
}

off64_t CapioServerChannel::seekData(const int fd, const off64_t offset) {
    START_LOG(capio_tid(), "call(fd=%ld, offset=%ld, tid=%ld)", fd, offset, _tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_SEEK_DATA, _tid, fd, offset);
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    _responses.read(&res);
    return res;
}

off64_t CapioServerChannel::seekEnd(const int fd) {
    START_LOG(capio_tid(), "call(fd=%ld, tid=%ld)", fd, _tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d", CAPIO_REQUEST_SEEK_END, _tid, fd);
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
    return readStat().st_size; // the server answers as to a stat
}

off64_t CapioServerChannel::seekHole(const int fd, const off64_t offset) {
    START_LOG(capio_tid(), "call(fd=%ld, offset=%ld, tid=%ld)", fd, offset, _tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_SEEK_HOLE, _tid, fd, offset);
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    _responses.read(&res);
    return res;
}

off64_t CapioServerChannel::seek(const int fd, const off64_t offset) {
    START_LOG(capio_tid(), "call(fd=%ld, offset=%ld, tid=%ld)", fd, offset, _tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_SEEK, _tid, fd, offset);
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    _responses.read(&res);
    return res;
}

struct stat CapioServerChannel::stat(const std::filesystem::path &path) {
    START_LOG(capio_tid(), "call(path=%s, tid=%ld)", path.c_str(), _tid);
    pathRequest(CAPIO_REQUEST_STAT, "", capio_virtual_path(path));
    return readStat();
}

off64_t CapioServerChannel::unlink(const std::filesystem::path &path) {
    START_LOG(capio_tid(), "call(path=%s, tid=%ld)", path.c_str(), _tid);
    pathRequest(CAPIO_REQUEST_UNLINK, "", capio_virtual_path(path));
    off64_t res;
    _responses.read(&res);
    return res;
}

off64_t CapioServerChannel::rmdir(const std::filesystem::path &dir_path) {
    START_LOG(capio_tid(), "call(dir_path=%s, tid=%ld)", dir_path.c_str(), _tid);
    pathRequest(CAPIO_REQUEST_RMDIR, "", capio_virtual_path(dir_path));
    off64_t res;
    _responses.read(&res);
    return res;
}

void CapioServerChannel::write(const int fd, const off64_t count) {
    START_LOG(capio_tid(), "call(fd=%ld, count=%ld, tid=%ld)", fd, count, _tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_WRITE, _tid, fd, count);
    LOG("req=%s", req);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
}

off64_t CapioServerChannel::consentToProceed(const std::filesystem::path &path,
                                             const std::string &source_func) {
    START_LOG(capio_tid(), "call(path=%s, tid=%ld, source_func=%s)", path.c_str(), _tid,
              source_func.c_str());
    pathRequest(CAPIO_REQUEST_CONSENT, "", capio_virtual_path(path));
    off64_t res;
    _responses.read(&res);
    LOG("Obtained from server %ld", res);
    return res;
}

off64_t CapioServerChannel::readFs(const int fd, const off64_t end_of_read) {
    START_LOG(capio_tid(), "call(fd=%d, end_of_read=%ld, tid=%ld)", fd, end_of_read, _tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_READ_FS, _tid, fd, end_of_read);
    _requests.write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    _responses.read(&res);
    LOG("Response to request is %ld", res);
    return res;
}
