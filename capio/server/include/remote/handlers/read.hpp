/**
 * @file read.hpp
 * @brief Server-to-server handlers for remote `read` and `getdents` requests and replies.
 *
 * On the home node, `remote_read_handler()` dispatches to `handle_remote_read()` on the
 * `RemoteListener` thread: if the requested data is ready (file committed, or firable and bytes
 * already stored), it replies immediately via `serve_remote_read()` (capped at
 * `Backend::max_file_transfer_size()`); otherwise it acquires a `CapioFileGuard` and spawns a
 * `ThreadManager` waiter running `wait_for_data()`. On the requesting server,
 * `remote_read_reply_handler()` runs on the `RemoteListener` thread, resolves the `RemoteReplies`
 * ID, stores the received bytes in the local replica, advances the file offset, and wakes the
 * blocked client.
 */
#ifndef CAPIO_SERVER_REMOTE_HANDLERS_READ_HPP
#define CAPIO_SERVER_REMOTE_HANDLERS_READ_HPP

#include <algorithm>
#include <utility>

#include "calf/StlLogger.h"
#include "remote/backend.hpp"
#include "remote/remote_replies.hpp"
#include "remote/requests.hpp"
#include "storage/file/guard.hpp"
#include "storage/manager.hpp"
#include "utils/common.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

/**
 * @brief Serve a remote read from a `CapioFile` kept alive by the caller, capping payload size at
 * `Backend::max_file_transfer_size()`.
 * @param c_file File to read on its home node.
 * @param dest Node name of the requesting peer server.
 * @param tid `RemoteReplies` correlation ID echoed back to @p dest.
 * @param fd Client file descriptor echoed back to @p dest.
 * @param count Byte count originally requested by the client.
 * @param offset Byte offset to read from.
 * @param complete `true` if @p c_file is committed.
 * @param is_getdents `true` if serving a directory listing (`getdents`).
 */
inline void serve_remote_read(const CapioFile &c_file, const std::string &dest, int tid, int fd,
                              off64_t count, off64_t offset, bool complete, bool is_getdents) {
    START_LOG(gettid(),
              "call(path=%s, dest=%s, tid=%d, fd=%d, count=%ld, offset=%ld, complete=%s, "
              "is_getdents=%s)",
              c_file.path().c_str(), dest.c_str(), tid, fd, count, offset,
              complete ? "true" : "false", is_getdents ? "true" : "false");

    // The backend cannot send more in one message (MTCL: 4 GiB); without this cap a
    // larger reply threw in send_file and the server died, leaving the reader waiting.
    const long int nbytes =
        std::min<long int>(remote_reply_size(c_file, offset), backend->max_file_transfer_size());
    const off64_t file_size = c_file.getStoredSize();

    c_file.useData(offset, nbytes, [&](char *data) {
        serve_remote_read_request(tid, fd, count, nbytes, file_size, complete, is_getdents, dest,
                                  data);
    });
}

/**
 * @brief Resolve @p path in `StorageManager` and serve a remote read via `serve_remote_read()`.
 * @param path Virtual path of the file on this home node.
 * @param dest Node name of the requesting peer server.
 * @param tid `RemoteReplies` correlation ID echoed back to @p dest.
 * @param fd Client file descriptor echoed back to @p dest.
 * @param count Byte count originally requested by the client.
 * @param offset Byte offset to read from.
 * @param complete `true` if the file is committed.
 * @param is_getdents `true` if serving a directory listing (`getdents`).
 */
inline void serve_remote_read(const std::filesystem::path &path, const std::string &dest, int tid,
                              int fd, off64_t count, off64_t offset, bool complete,
                              bool is_getdents) {
    serve_remote_read(storage_manager->get(path), dest, tid, fd, count, offset, complete,
                      is_getdents);
}

/**
 * @brief Deliver newly received read or `getdents` data from the local replica to the blocked
 * local client.
 *
 * Runs on the `RemoteListener` thread after `handle_remote_read_reply()` populates the local
 * `CapioFile` buffer. Updates the descriptor offset before replying so the client cannot close
 * @p fd before the new offset is persisted.
 *
 * @param tid Thread ID of the blocked local client.
 * @param fd Client file descriptor.
 * @param count Byte count requested by the client.
 * @param file_size Total stored size reported by the home node.
 * @param nbytes Number of bytes received from the home node.
 * @param complete `true` if the home node reported the file as committed.
 * @param is_getdents `true` to format and send `linux_dirent64` entries, `false` for raw data.
 */
inline void handle_read_reply(int tid, int fd, long count, off64_t file_size, off64_t nbytes,
                              bool complete, bool is_getdents) {
    START_LOG(
        gettid(),
        "call(tid=%d, fd=%d, count=%ld, file_size=%ld, nbytes=%ld, complete=%s, is_getdents=%s)",
        tid, fd, count, file_size, nbytes, complete ? "true" : "false",
        is_getdents ? "true" : "false");

    const std::filesystem::path &path = storage_manager->getPath(tid, fd);
    CapioFile &c_file                 = storage_manager->get(path);
    off64_t offset                    = storage_manager->getFileOffset(tid, fd);
    c_file.setRealFileSize(file_size);
    c_file.setCommitted(complete);

    off64_t end_of_sector = c_file.getSectorEnd(offset);
    c_file.createBuffer(path, false);
    off64_t bytes_read;
    off64_t end_of_read = offset + count;
    if (end_of_sector > end_of_read) {
        end_of_sector = end_of_read;
        bytes_read    = count;
    } else {
        bytes_read = end_of_sector - offset;
    }
    if (is_getdents) {
        send_dirent_to_client(tid, fd, c_file, offset, bytes_read);
    } else {
        // The offset is set before the reply: this runs on the remote listener thread, so once
        // the client has its answer it may close fd before the offset is stored.
        storage_manager->setFileOffset(tid, fd, offset + bytes_read);
        c_file.useData(offset, bytes_read, [&](char *data) {
            client_manager->replyToClientWithData(tid, offset + bytes_read, data, bytes_read);
        });
    }
}

/**
 * @brief Block on a `ThreadManager` waiter using @p guarded_file until data or commit is ready,
 * then reset the guard, re-resolve @p path, and reply to @p dest.
 * @param path Virtual path of the file on this home node.
 * @param dest Node name of the requesting peer server.
 * @param tid `RemoteReplies` correlation ID echoed back to @p dest.
 * @param fd Client file descriptor echoed back to @p dest.
 * @param count Byte count originally requested by the client.
 * @param offset Byte offset to read from.
 * @param wanted Minimum byte count required before a streaming read wakes.
 * @param is_getdents `true` if serving a directory listing (`getdents`).
 * @param streams `true` to wait for `offset + wanted` bytes (`waitForData()`), `false` to wait
 * for full commit (`waitForCommit()`).
 * @param guarded_file Guard keeping the `CapioFile` alive during the wait; reset before lookup.
 */
inline void wait_for_data(const std::filesystem::path &path, const std::string &dest, int tid,
                          int fd, off64_t count, off64_t offset, off64_t wanted, bool is_getdents,
                          bool streams, CapioFileGuard &guarded_file) {
    START_LOG(gettid(),
              "call(path=%s, dest=%s, tid=%d, fs=%d, count=%ld, offset=%ld, is_getdents=%s)",
              path.c_str(), dest.c_str(), tid, fd, count, offset, is_getdents ? "true" : "false");

    // wait that the wanted bytes are written, or the whole file if the reader must not see it
    // before
    if (streams) {
        guarded_file.waitForData(offset + wanted);
    } else {
        guarded_file.waitForCommit();
    }
    guarded_file.reset();
    if (thread_manager().stopped()) {
        return;
    }
    const auto file = storage_manager->tryGet(path);
    if (!file) {
        serve_remote_read_request(tid, fd, count, 0, 0, true, is_getdents, dest, nullptr);
        return;
    }
    serve_remote_read(file->get(), dest, tid, fd, count, offset, file->get().isCommitted(),
                      is_getdents);
}

/**
 * @brief Blocking compatibility wrapper that creates a `CapioFileGuard` and delegates to
 * `wait_for_data()`.
 * @param path Virtual path of the file on this home node.
 * @param dest Node name of the requesting peer server.
 * @param tid `RemoteReplies` correlation ID echoed back to @p dest.
 * @param fd Client file descriptor echoed back to @p dest.
 * @param count Byte count originally requested by the client.
 * @param offset Byte offset to read from.
 * @param wanted Minimum byte count required before a streaming read wakes.
 * @param is_getdents `true` if serving a directory listing (`getdents`).
 * @param streams `true` to wait for data instead of commit.
 */
inline void wait_for_data(const std::filesystem::path &path, const std::string &dest, int tid,
                          int fd, off64_t count, off64_t offset, off64_t wanted, bool is_getdents,
                          bool streams) {
    auto guarded_file = storage_manager->createFileGuard(path);
    if (!guarded_file) {
        serve_remote_read_request(tid, fd, count, 0, 0, true, is_getdents, dest, nullptr);
        return;
    }
    wait_for_data(path, dest, tid, fd, count, offset, wanted, is_getdents, streams, *guarded_file);
}

/**
 * @brief Serve a peer's `CAPIO_SERVER_REQUEST_READ` immediately on the `RemoteListener` thread or
 * offload blocking waits to a `ThreadManager` waiter.
 *
 * A non-firable file is held until commit, except when requested by one of its producers
 * (`REMOTE_READ_BY_PRODUCER`) or as a directory listing (`REMOTE_READ_GETDENTS`).
 *
 * @param path Virtual path of the file on this home node.
 * @param source Node name of the requesting peer server.
 * @param tid `RemoteReplies` correlation ID echoed back in the reply.
 * @param fd Client file descriptor echoed back in the reply.
 * @param count Requested byte count.
 * @param offset Starting byte offset.
 * @param flags Bitmask of `REMOTE_READ_GETDENTS` and `REMOTE_READ_BY_PRODUCER`.
 */
inline void handle_remote_read(const std::filesystem::path &path, const std::string &source,
                               int tid, int fd, off64_t count, off64_t offset, int flags) {
    const bool is_getdents = flags & REMOTE_READ_GETDENTS;
    START_LOG(gettid(),
              "call(path=%s, source=%s, tid=%d, fd=%d, count=%ld, offset=%ld, is_getdents=%s)",
              path.c_str(), source.c_str(), tid, fd, count, offset, is_getdents ? "true" : "false");

    CapioFile &c_file  = storage_manager->get(path);
    const bool firable = CapioCLEngine::get().isFirable(path);
    // A listing of a firable directory returns the entries that are there, and waits only for the
    // next one: the buffer of the client is larger than most directories
    const off64_t wanted =
        is_getdents && firable ? static_cast<off64_t>(sizeof(linux_dirent64)) : count;
    const bool data_available = offset + wanted <= c_file.getStoredSize();
    if (c_file.isCommitted() || (firable && data_available)) {
        serve_remote_read(c_file, source, tid, fd, count, offset, c_file.isCommitted(),
                          is_getdents);
    } else {
        const bool streams = firable || is_getdents || (flags & REMOTE_READ_BY_PRODUCER);
        auto guarded_file  = storage_manager->createFileGuard(path);
        if (!guarded_file) {
            serve_remote_read_request(tid, fd, count, 0, 0, true, is_getdents, source, nullptr);
            return;
        }
        thread_manager().startWaiter(thread_name("read", path, source, "its data"),
                                     [path, guarded_file = std::move(*guarded_file), source, tid,
                                      fd, count, offset, wanted, is_getdents, streams]() mutable {
                                         wait_for_data(path, source, tid, fd, count, offset, wanted,
                                                       is_getdents, streams, guarded_file);
                                     });
    }
}

/**
 * @brief Receive the binary payload of a `CAPIO_SERVER_REQUEST_READ_REPLY` into the local replica
 * and answer the waiting client via `handle_read_reply()`.
 *
 * Runs on the `RemoteListener` thread immediately after `remote_read_reply_handler()` resolves
 * the client thread ID from `RemoteReplies`.
 *
 * @param source Home node name that sent the payload.
 * @param tid Thread ID of the blocked local client.
 * @param fd Client file descriptor.
 * @param count Requested byte count.
 * @param nbytes Number of payload bytes attached by @p source.
 * @param file_size Total stored file size on @p source.
 * @param complete `true` if the file is committed on @p source.
 * @param is_getdents `true` if this reply answers a directory listing.
 */
inline void handle_remote_read_reply(const std::string &source, int tid, int fd, off64_t count,
                                     off64_t nbytes, off64_t file_size, bool complete,
                                     bool is_getdents) {
    START_LOG(gettid(),
              "call(source=%s, tid=%d, fd=%d, count=%ld, nbytes=%ld, file_size=%ld, complete=%s, "
              "is_getdents=%s)",
              source.c_str(), tid, fd, count, nbytes, file_size, complete ? "true" : "false",
              is_getdents ? "true" : "false");

    const std::filesystem::path &path = storage_manager->getPath(tid, fd);
    off64_t offset                    = storage_manager->getFileOffset(tid, fd);
    CapioFile &c_file                 = storage_manager->get(path);

    c_file.createBuffer(path, false);
    c_file.setRealFileSize(file_size);
    c_file.read(source, offset, nbytes);
    handle_read_reply(tid, fd, count, file_size, nbytes, complete, is_getdents);
}

/**
 * @brief Parse and dispatch `CAPIO_SERVER_REQUEST_READ` on the `RemoteListener` thread.
 *
 * Wire content: `"<id> <fd> <count> <offset> <flags> <path>"`, where `<id>` is the requester's
 * `RemoteReplies` correlation ID and `<flags>` combines `REMOTE_READ_*` bits.
 *
 * @param request Decoded remote read request from a peer server.
 */
inline void remote_read_handler(const RemoteRequest &request) {
    int tid, fd, flags, path_start = 0;
    off64_t count, offset;
    if (sscanf(request.get_content(), "%d %d %ld %ld %d %n", &tid, &fd, &count, &offset, &flags,
               &path_start) < 5 ||
        path_start == 0) {
        return;
    }
    handle_remote_read(request.get_content() + path_start, request.get_source(), tid, fd, count,
                       offset, flags);
}

/**
 * @brief Parse and dispatch `CAPIO_SERVER_REQUEST_READ_REPLY` on the `RemoteListener` thread.
 *
 * Wire content: `"<id> <fd> <count> <nbytes> <file_size> <complete> <is_getdents>"`, followed by
 * `<nbytes>` of binary payload. If `<id>` is no longer registered in `RemoteReplies` (for example
 * after a server-loss error or client exit), drains the payload with `discard_file()`.
 *
 * @param request Decoded remote read reply from the file's home node.
 */
inline void remote_read_reply_handler(const RemoteRequest &request) {
    const std::string &dest = request.get_source();
    off64_t count, nbytes, file_size;
    int id, fd, complete, is_getdents;
    sscanf(request.get_content(), "%d %d %ld %ld %ld %d %d", &id, &fd, &count, &nbytes, &file_size,
           &complete, &is_getdents);
    const auto tid = remote_replies->arrived(id);
    if (!tid) {
        discard_file(dest, nbytes);
        return;
    }
    handle_remote_read_reply(dest, *tid, fd, count, nbytes, file_size, complete, is_getdents);
}

#endif // CAPIO_SERVER_REMOTE_HANDLERS_READ_HPP
