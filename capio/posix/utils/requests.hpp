#ifndef CAPIO_POSIX_UTILS_REQUESTS_HPP
#define CAPIO_POSIX_UTILS_REQUESTS_HPP

#include "common/constants.hpp"
#include "common/requests.hpp"

#include "calf/SyscallLogger.h"
#include "env.hpp"
#include "filesystem.hpp"
#include "types.hpp"
#include "utils/tid.hpp"

inline thread_local CircularBuffer<char> *buf_requests;
inline thread_local CircularBuffer<off_t> *buff_response;

/**
 * Initialize request and response buffers
 * @param tid the thread the response buffer is for
 */
inline void init_client(const long tid) {
    buff_response =
        new CircularBuffer<off_t>(SHM_COMM_CHAN_NAME_RESP + std::to_string(tid), CAPIO_REQ_BUFF_CNT,
                                  sizeof(off_t), get_capio_workflow_name());
    buf_requests = new CircularBuffer<char>(SHM_COMM_CHAN_NAME, CAPIO_REQ_BUFF_CNT,
                                            CAPIO_REQ_MAX_SIZE, get_capio_workflow_name());
}

/**
 * Send a request that carries a path (open, stat, mkdir, rename, ...), in either variant.
 *
 * The request is "<code> <tid> <arguments><path>". The path goes last, so the server can read
 * everything after the arguments as the path, spaces included.
 *
 * A request is only CAPIO_REQ_MAX_SIZE (256) bytes long, and a path can be longer. In that case
 * the beginning of the path is sent first, split into as many CAPIO_REQUEST_PATH_PART requests as
 * needed, and the request itself carries only the end of the path. The server stores the parts it
 * receives from each thread and glues them back together when the request arrives. Each part
 * holds what is left of the 256 bytes after "<code> <tid> ", about 240 bytes. For example, a
 * 600-byte path for an open becomes three requests:
 *
 * @code
 *   PATH_PART <tid> <first ~244 bytes of the path>
 *   PATH_PART <tid> <next ~244 bytes>
 *   OPEN      <tid> <fd> <the last ~112 bytes>
 * @endcode
 *
 * Requests on an open file do not need this: they send the descriptor, and the server already
 * knows which path it belongs to.
 *
 * @param code
 * @param tid
 * @param arguments the arguments before the path, ending with a space
 * @param path
 */
inline void path_request(const int code, const long tid, const std::string &arguments,
                         const std::string_view path) {
    char req[CAPIO_REQ_MAX_SIZE];
    const size_t part_header =
        snprintf(req, sizeof(req), "%04d %ld ", CAPIO_REQUEST_PATH_PART, tid);
    const size_t header = part_header + arguments.size();

    std::string_view rest = path;
    while (header + rest.size() >= sizeof(req)) {
        const auto chunk = rest.substr(0, sizeof(req) - part_header - 1);
        snprintf(req, sizeof(req), "%04d %ld %.*s", CAPIO_REQUEST_PATH_PART, tid,
                 static_cast<int>(chunk.size()), chunk.data());
        buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
        rest.remove_prefix(chunk.size());
    }
    snprintf(req, sizeof(req), "%04d %ld %s%.*s", code, tid, arguments.c_str(),
             static_cast<int>(rest.size()), rest.data());
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
}

inline off64_t access_request(const std::filesystem::path &path, const long tid) {
    START_LOG(capio_tid(), "call(path=%s, tid=%ld)", path.c_str(), tid);
    path_request(CAPIO_REQUEST_ACCESS, tid, "", capio_virtual_path(path));
    off64_t res;
    buff_response->read(&res);
    return res;
}

inline void clone_request(const long parent_tid, const long child_tid) {
    START_LOG(capio_tid(), "call(parent_tid=%ld, child_tid=%ld)", parent_tid, child_tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d  %ld %ld", CAPIO_REQUEST_CLONE, parent_tid, child_tid);
    LOG("req=%s", req);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
}

/**
 * @brief Tell the server that @p tid closed @p fd
 * @param fd
 * @param tid
 * @param error FS variant: what the close failed with, 0 if it worked
 */
inline void close_request(const int fd, const long tid, const long error = 0) {
    START_LOG(capio_tid(), "call(fd=%ld, tid=%ld, error=%ld)", fd, tid, error);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_CLOSE, tid, fd, error);
    LOG("req=%s", req);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
}

inline off64_t rename_request(const long tid, const std::filesystem::path &old_path,
                              const std::filesystem::path &newpath, const bool new_is_capio) {
    START_LOG(capio_tid(), "call(tid=%ld, old_path=%s, new_path=%s)", tid, old_path.c_str(),
              newpath.c_str());
    // Both names in one request, written one after the other with no separator (a path can contain
    // any character). The length of the old name, sent first, tells the server where it ends. As
    // in rename_request_fs. A new name outside CAPIO_DIR is not sent: the file leaves the server.
    // TODO: write the file to its new name on the file system (#343)
    const auto old_name = capio_virtual_path(old_path);
    const auto new_name = new_is_capio ? capio_virtual_path(newpath) : std::string{};
    path_request(CAPIO_REQUEST_RENAME, tid, std::to_string(old_name.size()) + " ",
                 old_name + new_name);
    off64_t res;
    buff_response->read(&res);
    return res;
}

inline void rename_request_fs(const std::filesystem::path &old_path, const bool old_is_capio,
                              const std::filesystem::path &new_path, const bool new_is_capio,
                              const long tid) {
    START_LOG(capio_tid(), "call(tid=%ld, old_path=%s, new_path=%s)", tid, old_path.c_str(),
              new_path.c_str());
    // Both names go back to back. The length of the old name tells the server where it ends; a
    // separator would not work, since paths can contain spaces. A name outside CAPIO_DIR is not
    // sent: the server only needs to know that side is not CAPIO's.
    const auto old_name = old_is_capio ? capio_virtual_path(old_path) : std::string{};
    const auto new_name = new_is_capio ? capio_virtual_path(new_path) : std::string{};
    path_request(CAPIO_REQUEST_RENAME_FS, tid,
                 std::to_string(old_is_capio ? 1 : 0) + " " + std::to_string(new_is_capio ? 1 : 0) +
                     " " + std::to_string(old_name.size()) + " ",
                 old_name + new_name);
}

/// @param mode the permissions of the file, if this creates it
inline off64_t create_request(const int fd, const std::filesystem::path &path, const long tid,
                              const mode_t mode = CAPIO_ATTRIBUTE_UNCHANGED) {
    START_LOG(capio_tid(), "call(fd=%ld, path=%s, tid=%ld, mode=%o)", fd, path.c_str(), tid, mode);
    path_request(CAPIO_REQUEST_CREATE, tid, std::to_string(fd) + " " + std::to_string(mode) + " ",
                 capio_virtual_path(path));
    off64_t res;
    buff_response->read(&res);
    return res;
}

/**
 * @brief Tell the server that @p tid got the descriptor @p fd of @p path, or created @p path
 * @param path
 * @param fd -1 if none (mkdir)
 * @param produced whether that makes @p tid a producer of @p path: a CAPIO_FS_* value
 * @param tid
 */
inline void create_request_fs(const std::filesystem::path &path, const int fd, const int produced,
                              const long tid) {
    START_LOG(capio_tid(), "call(path=%s, fd=%d, produced=%d, tid=%ld)", path.c_str(), fd, produced,
              tid);
    // no reply
    path_request(CAPIO_REQUEST_CREATE_FS, tid,
                 std::to_string(fd) + " " + std::to_string(produced) + " ",
                 capio_virtual_path(path));
}

inline off64_t create_exclusive_request(const int fd, const std::filesystem::path &path,
                                        const long tid,
                                        const mode_t mode = CAPIO_ATTRIBUTE_UNCHANGED) {
    START_LOG(capio_tid(), "call(fd=%ld, path=%s, tid=%ld, mode=%o)", fd, path.c_str(), tid, mode);
    path_request(CAPIO_REQUEST_CREATE_EXCLUSIVE, tid,
                 std::to_string(fd) + " " + std::to_string(mode) + " ", capio_virtual_path(path));
    off64_t res;
    buff_response->read(&res);
    return res;
}

inline void dup_request(const int old_fd, const int new_fd, const long tid) {
    START_LOG(capio_tid(), "call(old_fd=%ld, new_fd=%ld, tid)", old_fd, new_fd, tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %d", CAPIO_REQUEST_DUP, tid, old_fd, new_fd);
    LOG("req=%s", req);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
}

inline void exit_group_request(const long tid) {
    START_LOG(capio_tid(), "call(tid=%ld)", tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld", CAPIO_REQUEST_EXIT_GROUP, tid);
    LOG("req=%s", req);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
}

inline off64_t getdents_request(const int fd, const off64_t count, bool is64bit, const long tid) {
    START_LOG(capio_tid(), "call(fd=%ld, count=%ld, is_64_bit=%s, tid=%ld)", fd, count,
              is64bit ? "true" : "false", tid);
    char req[CAPIO_REQ_MAX_SIZE];
    // The offset is for the FS server, which reads the directory on the file system: the memory
    // server knows it already
    sprintf(req, "%04d %ld %d %ld %ld", is64bit ? CAPIO_REQUEST_GETDENTS64 : CAPIO_REQUEST_GETDENTS,
            tid, fd, count, fd_table->offset(fd));
    LOG("req=%s", req);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    buff_response->read(&res);
    return res;
}

inline void handshake_named_request(const long tid, const long pid, const std::string &app_name,
                                    const bool wait = false) {
    START_LOG(capio_tid(), "call(tid=%ld, pid=%ld, app_name=%s)", tid, pid, app_name.c_str());
    // An FS client also sends its real CAPIO_DIR, where its files are: the directory the server
    // streams through, if it was started without -r
    const char variant = MEMORY_MODE(CAPIO_VARIANT_MEMORY) FS_MODE(CAPIO_VARIANT_FS);
    path_request(CAPIO_REQUEST_HANDSHAKE_NAMED, tid,
                 std::to_string(pid) + " " + app_name + " " + (wait ? "1" : "0") + " " + variant +
                     " ",
                 MEMORY_MODE("") FS_MODE(get_capio_dir().native()));

    // Every handshake waits for the server, so the server must be running before a client starts.
    // The answer is 1, or CAPIO_REPLY_VARIANT_REFUSED if the workflow uses the other library: the
    // two cannot be mixed yet.
    // TODO: drop the refusal once the two variants work together in one workflow (#337)
    off64_t res;
    buff_response->read(&res);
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

/// @brief Read the permissions and owner that follow the size and kind of a file found
inline void read_stat_attributes(CPStatResponse_t &response) {
    if (response.size < 0) {
        return;
    }
    off64_t mode, uid, gid;
    buff_response->read(&mode);
    buff_response->read(&uid);
    buff_response->read(&gid);
    response.mode = static_cast<mode_t>(mode);
    response.uid  = static_cast<uid_t>(uid);
    response.gid  = static_cast<gid_t>(gid);
}

/**
 * @brief Change the permissions or the owner of a file: of the one open as @p fd, or of @p path if
 * @p fd is -1. Values equal to CAPIO_ATTRIBUTE_UNCHANGED are left as they are.
 * @return 0, -1 if there is no such file, or CAPIO_REPLY_EXCLUDED
 */
inline off64_t setattr_request(const int fd, const std::filesystem::path &path, const mode_t mode,
                               const uid_t uid, const gid_t gid, const long tid) {
    START_LOG(capio_tid(), "call(fd=%d, path=%s, mode=%o, uid=%u, gid=%u, tid=%ld)", fd,
              path.c_str(), mode, uid, gid, tid);
    path_request(CAPIO_REQUEST_SETATTR, tid,
                 std::to_string(fd) + " " + std::to_string(mode) + " " + std::to_string(uid) + " " +
                     std::to_string(gid) + " ",
                 fd < 0 ? capio_virtual_path(path) : std::string{});
    off64_t res;
    buff_response->read(&res);
    return res;
}

inline CPStatResponse_t fstat_request(const int fd, const long tid) {
    START_LOG(capio_tid(), "call(fd=%ld, tid=%ld)", fd, tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d", CAPIO_REQUEST_FSTAT, tid, fd);
    LOG("req=%s", req);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
    CPStatResponse_t response;
    buff_response->read(&response.size);
    buff_response->read(&response.is_dir);
    read_stat_attributes(response);
    return response;
}

inline off64_t mkdir_request(const std::filesystem::path &path, const long tid,
                             const mode_t mode = CAPIO_ATTRIBUTE_UNCHANGED) {
    START_LOG(capio_tid(), "call(path=%s, tid=%ld, mode=%o)", path.c_str(), tid, mode);
    path_request(CAPIO_REQUEST_MKDIR, tid, std::to_string(mode) + " ", capio_virtual_path(path));
    off64_t res;
    buff_response->read(&res);
    return res;
}

inline off64_t open_request(const int fd, const std::filesystem::path &path, const long tid) {
    START_LOG(capio_tid(), "call(fd=%ld, path=%s, tid=%ld)", fd, path.c_str(), tid);
    path_request(CAPIO_REQUEST_OPEN, tid, std::to_string(fd) + " ", capio_virtual_path(path));
    off64_t res;
    buff_response->read(&res);
    return res;
}

/**
 * Ask the server to copy up to @p count bytes from @p fd_in at @p offset_in to @p fd_out at
 * @p offset_out, two CAPIO descriptors. The server copies at most up to the end of the data that
 * follows @p offset_in, and does not move the file offsets of the descriptors.
 *
 * @param fd_in
 * @param fd_out
 * @param offset_in
 * @param offset_out
 * @param count
 * @param tid
 * @return the number of bytes copied, 0 at the end of the input
 */
inline off64_t copy_file_range_request(const int fd_in, const int fd_out, const off64_t offset_in,
                                       const off64_t offset_out, const off64_t count,
                                       const long tid) {
    START_LOG(capio_tid(),
              "call(fd_in=%d, fd_out=%d, offset_in=%ld, offset_out=%ld, count=%ld, tid=%ld)", fd_in,
              fd_out, offset_in, offset_out, count, tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %d %ld %ld %ld", CAPIO_REQUEST_COPY_FILE_RANGE, tid, fd_in, fd_out,
            offset_in, offset_out, count);
    LOG("req=%s", req);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    buff_response->read(&res);
    LOG("Response to request is %ld", res);
    return res;
}

inline bool open_request_fs(const std::filesystem::path &path, const long tid) {
    START_LOG(capio_tid(), "call(path=%s, tid=%ld)", path.c_str(), tid);
    path_request(CAPIO_REQUEST_OPEN_FS, tid, "", capio_virtual_path(path));
    off64_t res;
    buff_response->read(&res);
    return res != 0;
}

inline off64_t read_request(const int fd, const off64_t count, const long tid) {
    START_LOG(capio_tid(), "call(fd=%ld, count=%ld, tid=%ld)", fd, count, tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_READ, tid, fd, count);
    LOG("req=%s", req);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    buff_response->read(&res);
    LOG("Response to request is %ld", res);
    return res;
}

inline off64_t seek_data_request(const int fd, const off64_t offset, const long tid) {
    START_LOG(capio_tid(), "call(fd=%ld, offset=%ld, tid=%ld)", fd, offset, tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_SEEK_DATA, tid, fd, offset);
    LOG("req=%s", req);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    buff_response->read(&res);
    return res;
}

inline off64_t seek_end_request(const int fd, const long tid) {
    START_LOG(capio_tid(), "call(fd=%ld, tid=%ld)", fd, tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d", CAPIO_REQUEST_SEEK_END, tid, fd);
    LOG("req=%s", req);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
    // The server answers as to a stat
    CPStatResponse_t response;
    buff_response->read(&response.size);
    buff_response->read(&response.is_dir);
    read_stat_attributes(response);
    return response.size;
}

inline off64_t seek_hole_request(const int fd, const off64_t offset, const long tid) {
    START_LOG(capio_tid(), "call(fd=%ld, offset=%ld, tid=%ld)", fd, offset, tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_SEEK_HOLE, tid, fd, offset);
    LOG("req=%s", req);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    buff_response->read(&res);
    return res;
}

inline off64_t seek_request(const int fd, const off64_t offset, const long tid) {
    START_LOG(capio_tid(), "call(fd=%ld, offset=%ld, tid=%ld)", fd, offset, tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_SEEK, tid, fd, offset);
    LOG("req=%s", req);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    buff_response->read(&res);
    return res;
}

inline CPStatResponse_t stat_request(const std::filesystem::path &path, const long tid) {
    START_LOG(capio_tid(), "call(path=%s, tid=%ld)", path.c_str(), tid);
    path_request(CAPIO_REQUEST_STAT, tid, "", capio_virtual_path(path));
    off64_t file_size;
    buff_response->read(&file_size);
    if (file_size == CAPIO_REPLY_EXCLUDED) {
        return {CAPIO_REPLY_EXCLUDED, -1};
    }
    CPStatResponse_t response;
    response.size = file_size;
    LOG("Received file size = %d", file_size);
    buff_response->read(&response.is_dir);
    LOG("Received is_dir = %d", response.is_dir);
    read_stat_attributes(response);
    return response;
}

inline off64_t unlink_request(const std::filesystem::path &path, const long tid) {
    START_LOG(capio_tid(), "call(path=%s, tid=%ld)", path.c_str(), tid);
    path_request(CAPIO_REQUEST_UNLINK, tid, "", capio_virtual_path(path));
    off64_t res;
    buff_response->read(&res);
    return res;
}

inline off64_t rmdir_request(const std::filesystem::path &dir_path, long tid) {
    START_LOG(capio_tid(), "call(dir_path=%s, tid=%ld)", dir_path.c_str(), tid);
    path_request(CAPIO_REQUEST_RMDIR, tid, "", capio_virtual_path(dir_path));
    off64_t res;
    buff_response->read(&res);
    return res;
}

inline void write_request(const int fd, const off64_t count, const long tid) {
    START_LOG(capio_tid(), "call(fd=%ld, count=%ld, tid=%ld)", fd, count, tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_WRITE, tid, fd, count);
    LOG("req=%s", req);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
}

inline off64_t consent_to_proceed_request(const std::filesystem::path &path, const long tid,
                                          const std::string &source_func) {
    START_LOG(capio_tid(), "call(path=%s, tid=%ld, source_func=%s)", path.c_str(), tid,
              source_func.c_str());
    path_request(CAPIO_REQUEST_CONSENT, tid, "", capio_virtual_path(path));
    off64_t res;
    buff_response->read(&res);
    LOG("Obtained from server %ld", res);
    return res;
}

/// @brief Ask the server how many bytes of the file open as @p fd can be read, up to @p end_of_read
/// (waiting for them if needed). Only the descriptor is sent: the server learned its path when
/// the file was opened (CAPIO_REQUEST_CREATE_FS).
inline off64_t read_request_fs(const int fd, const off64_t end_of_read, const long tid) {
    START_LOG(capio_tid(), "call(fd=%d, end_of_read=%ld, tid=%ld)", fd, end_of_read, tid);
    char req[CAPIO_REQ_MAX_SIZE];
    sprintf(req, "%04d %ld %d %ld", CAPIO_REQUEST_READ_FS, tid, fd, end_of_read);
    buf_requests->write(req, CAPIO_REQ_MAX_SIZE);
    off64_t res;
    buff_response->read(&res);
    LOG("Response to request is %ld", res);
    return res;
}

#endif // CAPIO_POSIX_UTILS_REQUESTS_HPP
