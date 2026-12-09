#ifndef CAPIO_REMOTE_REQUESTS_HPP
#define CAPIO_REMOTE_REQUESTS_HPP

#include <cstdio>
#include <filesystem>
#include <sstream>
#include <string>

#include "common/requests.hpp"
#include "remote/home_node_service.hpp"
#include "storage/manager.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"

/// @brief A request to another server, in the one format of all of them: "<code> <field> <field>
/// ... <path>", separated by one space. The path (or the paths) is the rest of the request, so it
/// may hold spaces, and is left out if empty. The request is ended by a terminator of its own,
/// since the backends send message_len bytes (MTCL) or message_len + 1 (MPI): both read only what
/// the string holds.
template <typename... Fields>
inline std::string server_request(const int code, const std::filesystem::path &path,
                                  const Fields &...fields) {
    char code_str[8];
    snprintf(code_str, sizeof(code_str), "%04d", code);
    std::ostringstream message;
    message << code_str;
    ((message << ' ' << fields), ...);
    if (!path.empty()) {
        message << ' ' << path.native();
    }
    std::string text = message.str();
    text.push_back('\0');
    return text;
}

/// @brief Send the home the data [@p offset, @p end) of a file written here. Nothing if this
/// server is the home, or the home is unknown. With @p end equal to @p offset the home only
/// creates the file.
inline void forward_data(const std::filesystem::path &path, const CapioFile &c_file,
                         off64_t offset, const off64_t end) {
    START_LOG(gettid(), "call(path=%s, offset=%ld, end=%ld)", path.c_str(), offset, end);
    const auto home = home_node_service->getHome(path);
    if (!home || *home == backend->get_node_name()) {
        return;
    }
    if (offset >= end) {
        const std::string message = server_request(CAPIO_SERVER_REQUEST_WRITE, path, offset, 0);
        backend->send_request(message.c_str(), static_cast<int>(message.size()), *home);
        return;
    }
    while (offset < end) {
        const off64_t nbytes = std::min<off64_t>(end - offset, backend->max_file_transfer_size());
        const std::string message =
            server_request(CAPIO_SERVER_REQUEST_WRITE, path, offset, nbytes);
        backend->send_file(message.c_str(), static_cast<int>(message.size()),
                           c_file.getBuffer() + offset, nbytes, *home);
        offset += nbytes;
    }
}

/// @brief Tell the home that a producer here closed the file, if the home is another server
inline void forward_close(const std::filesystem::path &path) {
    if (const auto home = home_node_service->getHome(path);
        home && *home != backend->get_node_name()) {
        const std::string message = server_request(CAPIO_SERVER_REQUEST_CLOSE, path);
        backend->send_request(message.c_str(), static_cast<int>(message.size()), *home);
    }
}

inline void serve_remote_stat_request(const std::filesystem::path &path, int source_tid,
                                      off64_t file_size, bool is_dir, const std::string &dest) {
    const std::string message =
        server_request(CAPIO_SERVER_REQUEST_STAT_REPLY, path, source_tid, file_size, is_dir);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), dest);
}

inline off64_t remote_reply_size(const CapioFile &c_file, const off64_t offset) {
    const off64_t nbytes             = std::max<off64_t>(0, c_file.getStoredSize() - offset);
    const off64_t prefetch_data_size = RuntimeConfiguration::get().getPrefetchDataSize();
    return prefetch_data_size != 0 && nbytes > prefetch_data_size ? prefetch_data_size : nbytes;
}

inline void serve_remote_read_request(int tid, int fd, off64_t count, long int nbytes,
                                      const off64_t file_size, bool complete, bool is_getdents,
                                      const std::string &dest, char *file) {
    START_LOG(gettid(), "call()");
    const std::string message = server_request(CAPIO_SERVER_REQUEST_READ_REPLY, "", tid, fd, count,
                                               nbytes, file_size, complete, is_getdents);
    backend->send_file(message.c_str(), static_cast<int>(message.size()), file, nbytes, dest);
}

/// @brief Ask @p dest, the home of @p path, for its size and kind on behalf of client @p tid
inline void handle_remote_stat_request(int tid, const std::filesystem::path &path,
                                       const std::string &dest) {
    START_LOG(gettid(), "call(tid=%d, path=%s, dest=%s)", tid, path.c_str(), dest.c_str());
    const std::string message = server_request(CAPIO_SERVER_REQUEST_STAT, path, tid);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), dest);
}

/// @brief Ask @p dest, the home of the file open as @p fd, for the data a read or getdents needs
inline void handle_remote_read_request(int tid, int fd, off64_t count, bool is_getdents,
                                       const std::string &dest) {
    START_LOG(gettid(), "call(tid=%d, fd=%d, count=%ld, is_getdents=%s, dest=%s)", tid, fd, count,
              is_getdents ? "true" : "false", dest.c_str());

    // If it is not in cache then send the request to the remote node
    const std::filesystem::path &path = storage_manager->getPath(tid, fd);
    off64_t offset                    = storage_manager->getFileOffset(tid, fd);
    const std::string message =
        server_request(CAPIO_SERVER_REQUEST_READ, path, tid, fd, count, offset, is_getdents);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), dest);
}

/// @brief Ask @p dest, the home of @p path, to unlink it for client @p tid. With a negative @p tid
/// no client waits: another file was renamed onto this name, and the home drops it.
inline void handle_remote_unlink_request(int tid, const std::filesystem::path &path,
                                         const std::string &dest) {
    START_LOG(gettid(), "call(tid=%d, path=%s, dest=%s)", tid, path.c_str(), dest.c_str());
    const std::string message = server_request(CAPIO_SERVER_REQUEST_UNLINK, path, tid);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), dest);
}

/// @brief Ask @p dest, the home of @p oldpath, to rename it to @p newpath for client @p tid, or to
/// make it leave CAPIO_DIR if @p newpath is empty
inline void handle_remote_rename_request(int tid, const std::filesystem::path &oldpath,
                                         const std::filesystem::path &newpath,
                                         const std::string &dest) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s, newpath=%s, dest=%s)", tid, oldpath.c_str(),
              newpath.c_str(), dest.c_str());
    // The two names are written one after the other, so that either may hold spaces
    const std::string message = server_request(CAPIO_SERVER_REQUEST_RENAME,
                                               oldpath.native() + newpath.native(), tid,
                                               oldpath.native().size());
    backend->send_request(message.c_str(), static_cast<int>(message.size()), dest);
}

inline void handle_remote_copy_file_range_request(const int tid, const int fd_in, const int fd_out,
                                                  const std::filesystem::path &path_in,
                                                  const off64_t offset_in, const off64_t offset_out,
                                                  const off64_t count, const std::string &dest) {
    START_LOG(gettid(),
              "call(tid=%d, fd_in=%d, fd_out=%d, path_in=%s, offset_in=%ld, count=%ld, dest=%s)",
              tid, fd_in, fd_out, path_in.c_str(), offset_in, count, dest.c_str());
    const std::string message = server_request(CAPIO_SERVER_REQUEST_COPY_FILE_RANGE, path_in, tid,
                                               fd_in, fd_out, offset_in, offset_out, count);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), dest);
}

inline void serve_remote_copy_file_range_request(const int tid, const int fd_in, const int fd_out,
                                                 const off64_t offset_in, const off64_t offset_out,
                                                 const off64_t count, const off64_t nbytes,
                                                 const off64_t file_size, const bool complete,
                                                 const std::string &dest, char *data) {
    START_LOG(gettid(), "call(tid=%d, offset_in=%ld, nbytes=%ld, dest=%s)", tid, offset_in, nbytes,
              dest.c_str());
    const std::string message =
        server_request(CAPIO_SERVER_REQUEST_COPY_FILE_RANGE_REPLY, "", tid, fd_in, fd_out,
                       offset_in, offset_out, count, nbytes, file_size, complete);
    backend->send_file(message.c_str(), static_cast<int>(message.size()), data, nbytes, dest);
}

#endif // CAPIO_REMOTE_REQUESTS_HPP
