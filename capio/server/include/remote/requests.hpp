/**
 * @file remote/requests.hpp
 * @brief Wire-format builders and client-side/home-side request senders for server-to-server
 * remote operations.
 *
 * Every server-to-server request is formatted by `server_request()` as a NUL-terminated ASCII
 * string `"<code> <field1> <field2> ... <path>"` with the path placed last so embedded spaces are
 * preserved. Forwarded client operations register a correlation ID with `RemoteReplies::expect()`
 * before sending so replies wake the exact waiting client and peer loss fails blocked clients with
 * `CAPIO_REPLY_SERVER_LOST`.
 */
#ifndef CAPIO_REMOTE_REQUESTS_HPP
#define CAPIO_REMOTE_REQUESTS_HPP

#include <cstdio>
#include <filesystem>
#include <sstream>
#include <string>
#include <vector>

#include "client-manager/manager.hpp"
#include "common/requests.hpp"
#include "remote/home_node_service.hpp"
#include "remote/remote_replies.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"

/**
 * @brief Format a NUL-terminated server-to-server request string.
 *
 * Wire format: `"%04d <fields...> <path>\0"` with single-space separators. Putting @p path last
 * allows arbitrary spaces inside path names (omitted when @p path is empty). An explicit trailing
 * NUL is appended so both `MTCLBackend`/`TailnetBackend` (which send `message_len` bytes) and
 * `MPIBackend` (which sends `message_len + 1`) deliver a NUL-terminated buffer without reading
 * past the string.
 *
 * @tparam Fields Stream-insertable field types serialized before @p path.
 * @param code `CAPIO_SERVER_REQUEST_*` code formatted as 4 zero-padded decimal digits.
 * @param path Trailing virtual path (or empty path if the request carries no path).
 * @param fields Space-separated scalar arguments serialized before @p path.
 * @return Serialized wire string including its explicit trailing `'\0'`.
 */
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

/**
 * @brief Convert a POSIX `timespec` to total nanoseconds for wire serialization.
 * @param time Timestamp with seconds and nanoseconds fields.
 * @return Timestamp encoded as a single 64-bit nanosecond count.
 */
inline long long to_nanoseconds(const timespec &time) {
    return time.tv_sec * 1000000000LL + time.tv_nsec;
}

/**
 * @brief Decode a nanosecond wire timestamp back into a POSIX `timespec`.
 * @param time Timestamp encoded by `to_nanoseconds()`.
 * @return Equivalent `timespec` `{tv_sec, tv_nsec}`.
 */
inline timespec from_nanoseconds(const long long time) {
    return {time / 1000000000LL, time % 1000000000LL};
}

/**
 * @brief Send a `CAPIO_SERVER_REQUEST_STAT_REPLY` from the home node back to @p dest.
 *
 * Wire content: `"<id> <size> <mode> <uid> <gid> <atime_ns> <mtime_ns> <ctime_ns> <path>"`.
 *
 * @param path Virtual path that was stated.
 * @param source_tid `RemoteReplies` request ID echoed back to the requesting server.
 * @param statbuf File attributes to transmit (`st_size == -1` indicates a missing file).
 * @param dest Node name of the requesting peer server.
 */
inline void serve_remote_stat_request(const std::filesystem::path &path, int source_tid,
                                      const struct stat &statbuf, const std::string &dest) {
    const std::string message = server_request(
        CAPIO_SERVER_REQUEST_STAT_REPLY, path, source_tid, statbuf.st_size, statbuf.st_mode,
        statbuf.st_uid, statbuf.st_gid, to_nanoseconds(statbuf.st_atim),
        to_nanoseconds(statbuf.st_mtim), to_nanoseconds(statbuf.st_ctim));
    backend->send_request(message.c_str(), static_cast<int>(message.size()), dest);
}

/**
 * @brief Compute how many bytes to return in a remote read or `copy_file_range` reply starting at
 * @p offset, capped by `RuntimeConfiguration::getPrefetchDataSize()` when configured.
 * @param c_file File being read on its home node.
 * @param offset Starting byte offset requested by the peer.
 * @return Number of available bytes to include in the reply (`>= 0`).
 */
inline off64_t remote_reply_size(const CapioFile &c_file, const off64_t offset) {
    const off64_t nbytes             = std::max<off64_t>(0, c_file.getStoredSize() - offset);
    const off64_t prefetch_data_size = RuntimeConfiguration::get().getPrefetchDataSize();
    return prefetch_data_size != 0 && nbytes > prefetch_data_size ? prefetch_data_size : nbytes;
}

/**
 * @brief Send a `CAPIO_SERVER_REQUEST_READ_REPLY` together with its @p nbytes payload via
 * `Backend::send_file()`.
 *
 * Wire content: `"<id> <fd> <count> <nbytes> <file_size> <complete> <is_getdents>"` followed by
 * @p nbytes of binary payload.
 *
 * @param tid `RemoteReplies` request ID echoed back to the requesting server.
 * @param fd Client file descriptor on the requesting server.
 * @param count Byte count originally requested by the client.
 * @param nbytes Number of payload bytes transmitted from @p file.
 * @param file_size Total stored size of the file on the home node.
 * @param complete `true` if the file is committed on the home node.
 * @param is_getdents `true` if the reply answers a directory listing (`getdents`).
 * @param dest Node name of the requesting peer server.
 * @param file Pointer to @p nbytes of readable file data (may be `nullptr` when @p nbytes is `0`).
 */
inline void serve_remote_read_request(int tid, int fd, off64_t count, long int nbytes,
                                      const off64_t file_size, bool complete, bool is_getdents,
                                      const std::string &dest, char *file) {
    START_LOG(gettid(), "call()");
    const std::string message = server_request(CAPIO_SERVER_REQUEST_READ_REPLY, "", tid, fd, count,
                                               nbytes, file_size, complete, is_getdents);
    backend->send_file(message.c_str(), static_cast<int>(message.size()), file, nbytes, dest);
}

/**
 * @brief Forward a client `stat` request to the file's home node @p dest.
 *
 * Registers @p tid in `RemoteReplies` with `ReplyFormat::STAT` before sending
 * `CAPIO_SERVER_REQUEST_STAT` (`"<id> <path>"`). If @p dest is disconnected, `expect()` answers
 * the client with `CAPIO_REPLY_SERVER_LOST` and nothing is sent.
 *
 * @param tid Thread ID of the blocked local client.
 * @param path Virtual path to stat.
 * @param dest Home node name of @p path.
 */
inline void handle_remote_stat_request(int tid, const std::filesystem::path &path,
                                       const std::string &dest) {
    START_LOG(gettid(), "call(tid=%d, path=%s, dest=%s)", tid, path.c_str(), dest.c_str());
    const auto id = remote_replies->expect(tid, dest, RemoteReplies::ReplyFormat::STAT);
    if (!id) {
        return;
    }
    const std::string message = server_request(CAPIO_SERVER_REQUEST_STAT, path, *id);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), dest);
}

/// @brief Bit flag in `CAPIO_SERVER_REQUEST_READ` indicating a directory listing (`getdents`).
constexpr int REMOTE_READ_GETDENTS    = 1;
/// @brief Bit flag in `CAPIO_SERVER_REQUEST_READ` indicating that the reader is also a producer of
/// the file (so the home node does not block it waiting for commit).
constexpr int REMOTE_READ_BY_PRODUCER = 2;

/**
 * @brief Forward a client `read` or `getdents` request to the file's home node @p dest.
 *
 * Registers @p tid in `RemoteReplies` with `ReplyFormat::NUMBER` before sending
 * `CAPIO_SERVER_REQUEST_READ` (`"<id> <fd> <count> <offset> <flags> <path>"`).
 *
 * @param tid Thread ID of the blocked local client.
 * @param fd Client file descriptor whose path and current offset are read from `StorageManager`.
 * @param count Requested number of bytes to read.
 * @param is_getdents `true` if the operation is a directory listing (`getdents`).
 * @param dest Home node name of the open file.
 */
inline void handle_remote_read_request(int tid, int fd, off64_t count, bool is_getdents,
                                       const std::string &dest) {
    START_LOG(gettid(), "call(tid=%d, fd=%d, count=%ld, is_getdents=%s, dest=%s)", tid, fd, count,
              is_getdents ? "true" : "false", dest.c_str());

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

/**
 * @brief Forward a client `copy_file_range` input fetch to the input file's home node @p dest.
 *
 * Registers @p tid in `RemoteReplies` with `ReplyFormat::NUMBER` and sends
 * `CAPIO_SERVER_REQUEST_COPY_FILE_RANGE`
 * (`"<id> <fd_in> <fd_out> <offset_in> <offset_out> <count> <path_in>"`).
 *
 * @param tid Thread ID of the blocked local client.
 * @param fd_in Client descriptor for the input file.
 * @param fd_out Client descriptor for the output file.
 * @param path_in Virtual path of the input file stored on @p dest.
 * @param offset_in Byte offset in the input file to read from.
 * @param offset_out Byte offset in the output file to write to.
 * @param count Maximum number of bytes to copy.
 * @param dest Home node name of @p path_in.
 */
inline void handle_remote_copy_file_range_request(const int tid, const int fd_in, const int fd_out,
                                                  const std::filesystem::path &path_in,
                                                  const off64_t offset_in, const off64_t offset_out,
                                                  const off64_t count, const std::string &dest) {
    START_LOG(gettid(),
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

/**
 * @brief Send a `CAPIO_SERVER_REQUEST_COPY_FILE_RANGE_REPLY` together with its @p nbytes payload
 * via `Backend::send_file()`.
 *
 * Wire content:
 * `"<id> <fd_in> <fd_out> <offset_in> <offset_out> <count> <nbytes> <file_size> <complete>"`
 * followed by @p nbytes of binary payload.
 *
 * @param tid `RemoteReplies` request ID echoed back to the requesting server.
 * @param fd_in Client input file descriptor echoed from the request.
 * @param fd_out Client output file descriptor echoed from the request.
 * @param offset_in Input file offset echoed from the request.
 * @param offset_out Output file offset echoed from the request.
 * @param count Requested copy byte count echoed from the request.
 * @param nbytes Number of input bytes attached in @p data.
 * @param file_size Total stored size of the input file on the home node.
 * @param complete `true` if the input file is committed on the home node.
 * @param dest Node name of the requesting peer server.
 * @param data Pointer to @p nbytes of readable input data (may be `nullptr` when @p nbytes is `0`).
 */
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

/**
 * @brief Receive and discard an attached file payload when no client is awaiting the reply.
 *
 * Consuming the payload keeps stream/message framing synchronized for subsequent messages from
 * @p source (especially on backends where `recv_file()` reads a follow-up message).
 *
 * @param source Node name of the peer that sent the payload.
 * @param nbytes Number of payload bytes to read and discard (no-op if `<= 0`).
 */
inline void discard_file(const std::string &source, const off64_t nbytes) {
    if (nbytes > 0) {
        std::vector<char> dropped(static_cast<std::size_t>(nbytes));
        backend->recv_file(dropped.data(), nbytes, source);
    }
}

#endif // CAPIO_REMOTE_REQUESTS_HPP
