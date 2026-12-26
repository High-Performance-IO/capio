#ifndef CAPIO_REMOTE_REQUESTS_HPP
#define CAPIO_REMOTE_REQUESTS_HPP

#include <cstdio>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

#include "client-manager/client_manager.hpp"
#include "common/platform.hpp"
#include "common/requests.hpp"
#include "remote/home_node_service.hpp"
#include "remote/remote_replies.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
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

/// @brief A time as one number, as messages between servers carry it
inline long long to_nanoseconds(const timespec &time) {
    return time.tv_sec * 1000000000LL + time.tv_nsec;
}

inline timespec from_nanoseconds(const long long time) {
    return {time / 1000000000LL, time % 1000000000LL};
}

/// @brief "<tid> <size> <mode> <uid> <gid> <access time> <modification time> <change time> <path>",
/// the times in nanoseconds
inline void serve_remote_stat_request(const std::filesystem::path &path, int source_tid,
                                      const struct stat &statbuf, const std::string &dest) {
    const std::string message = server_request(
        CAPIO_SERVER_REQUEST_STAT_REPLY, path, source_tid, statbuf.st_size, statbuf.st_mode,
        statbuf.st_uid, statbuf.st_gid, to_nanoseconds(StatTimes::access(statbuf)),
        to_nanoseconds(StatTimes::modify(statbuf)), to_nanoseconds(StatTimes::change(statbuf)));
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
    START_LOG(capio_tid(), "call()");
    const std::string message = server_request(CAPIO_SERVER_REQUEST_READ_REPLY, "", tid, fd, count,
                                               nbytes, file_size, complete, is_getdents);
    backend->send_file(message.c_str(), static_cast<int>(message.size()), file, nbytes, dest);
}

/// @brief Ask @p dest, the home of @p path, for its size and kind on behalf of client @p tid
inline void handle_remote_stat_request(int tid, const std::filesystem::path &path,
                                       const std::string &dest) {
    START_LOG(capio_tid(), "call(tid=%d, path=%s, dest=%s)", tid, path.c_str(), dest.c_str());
    const auto id = remote_replies->expect(tid, dest, RemoteReplies::ReplyFormat::STAT);
    if (!id) {
        return;
    }
    const std::string message = server_request(CAPIO_SERVER_REQUEST_STAT, path, *id);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), dest);
}

/// @brief Flags of a remote read request: a getdents, and a reader that also produces the file
constexpr int REMOTE_READ_GETDENTS    = 1;
constexpr int REMOTE_READ_BY_PRODUCER = 2;

/// @brief Ask @p dest, the home of the file open as @p fd, for the data a read or getdents needs
inline void handle_remote_read_request(int tid, int fd, off64_t count, bool is_getdents,
                                       const std::string &dest) {
    START_LOG(capio_tid(), "call(tid=%d, fd=%d, count=%ld, is_getdents=%s, dest=%s)", tid, fd,
              count, is_getdents ? "true" : "false", dest.c_str());

    // If it is not in cache then send the request to the remote node
    const std::filesystem::path &path = storage_manager->getPath(tid, fd);
    off64_t offset                    = storage_manager->getFileOffset(tid, fd);
    // the home cannot tell, and must not make a producer wait for the commit of its own file
    const bool by_producer =
        CapioCLEngine::get().isProducer(path, client_manager->getAppName(tid)) ||
        client_manager->isProducer(tid, path);
    const int flags =
        (is_getdents ? REMOTE_READ_GETDENTS : 0) | (by_producer ? REMOTE_READ_BY_PRODUCER : 0);
    const auto id = remote_replies->expect(tid, dest, RemoteReplies::ReplyFormat::NUMBER);
    if (!id) {
        return;
    }
    const std::string message =
        server_request(CAPIO_SERVER_REQUEST_READ, path, *id, fd, count, offset, flags);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), dest);
}

inline void handle_remote_copy_file_range_request(const int tid, const int fd_in, const int fd_out,
                                                  const std::filesystem::path &path_in,
                                                  const off64_t offset_in, const off64_t offset_out,
                                                  const off64_t count, const std::string &dest) {
    START_LOG(capio_tid(),
              "call(tid=%d, fd_in=%d, fd_out=%d, path_in=%s, offset_in=%ld, count=%ld, dest=%s)",
              tid, fd_in, fd_out, path_in.c_str(), offset_in, count, dest.c_str());
    const auto id = remote_replies->expect(tid, dest, RemoteReplies::ReplyFormat::NUMBER);
    if (!id) {
        return;
    }
    const std::string message = server_request(CAPIO_SERVER_REQUEST_COPY_FILE_RANGE, path_in, *id,
                                               fd_in, fd_out, offset_in, offset_out, count);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), dest);
}

inline void serve_remote_copy_file_range_request(const int tid, const int fd_in, const int fd_out,
                                                 const off64_t offset_in, const off64_t offset_out,
                                                 const off64_t count, const off64_t nbytes,
                                                 const off64_t file_size, const bool complete,
                                                 const std::string &dest, char *data) {
    START_LOG(capio_tid(), "call(tid=%d, offset_in=%ld, nbytes=%ld, dest=%s)", tid, offset_in,
              nbytes, dest.c_str());
    const std::string message =
        server_request(CAPIO_SERVER_REQUEST_COPY_FILE_RANGE_REPLY, "", tid, fd_in, fd_out,
                       offset_in, offset_out, count, nbytes, file_size, complete);
    backend->send_file(message.c_str(), static_cast<int>(message.size()), data, nbytes, dest);
}

/// @brief Receive and discard the @p nbytes of data attached to a reply from @p source, when no
/// client is waiting for that reply. The data must still be received, because the next message from
/// @p source comes after it.
inline void discard_file(const std::string &source, const off64_t nbytes) {
    if (nbytes > 0) {
        std::vector<char> dropped(static_cast<std::size_t>(nbytes));
        backend->recv_file(dropped.data(), nbytes, source);
    }
}

#endif // CAPIO_REMOTE_REQUESTS_HPP
