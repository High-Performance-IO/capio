/**
 * @file location.hpp
 * @brief Server-to-server handlers for home-node discovery/synchronization and remote file
 * mutations (unlink, truncate, rename, create, write, close).
 *
 * All request handlers in this file are invoked synchronously on the `RemoteListener` thread;
 * every request puts its virtual path (or concatenated old/new paths) last so paths containing
 * spaces are preserved. Reply handlers (`*_reply_handler`) resolve the `RemoteReplies` correlation
 * ID to wake the blocked local client thread, while `watch_commit()` spawns a `ThreadManager`
 * waiter to poll CAPIO-CL for out-of-band commit rules without blocking the listener thread.
 */
#ifndef CAPIO_SERVER_REMOTE_HANDLERS_LOCATION_HPP
#define CAPIO_SERVER_REMOTE_HANDLERS_LOCATION_HPP

#include <cstdio>

#include "calf/StlLogger.h"
#include "client-manager/manager.hpp"
#include "handlers.hpp"
#include "remote/backend.hpp"
#include "remote/home_node_service.hpp"
#include "remote/remote_replies.hpp"
#include "remote/requests.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_LOCATION_ANNOUNCE` when a peer claims home ownership of a
 * file.
 *
 * Wire content: `"<path>"`. Runs on the `RemoteListener` thread. If this server also created the
 * same regular file locally, settles the conflict via `HomeNodeService::settleConflict()`; if
 * this server yields, removes its local directory entry and forwards any buffered sectors and
 * commit state to the winning home node.
 *
 * @param request Decoded remote announcement whose content is the virtual file path.
 */
inline void remote_location_announce_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, path=%s)", request.get_source().c_str(),
              request.get_content());
    const std::filesystem::path path(request.get_content());
    const auto c_file = storage_manager->tryGet(path);
    if (!c_file || c_file->get().isDirectory() || !home_node_service->isHomeNode(path)) {
        home_node_service->learn(path, request.get_source());
        return;
    }
    // Both servers created the file before hearing from each other: only one keeps it, and gets
    // what this one wrote
    if (home_node_service->settleConflict(path, request.get_source())) {
        storage_manager->removeLocalDirectoryEntry(path);
        const auto sectors = c_file->get().getSectors();
        for (const auto &[start, end] : sectors) {
            c_file->get().forwardData(start, end);
        }
        if (c_file->get().isCommitted()) {
            c_file->get().commitOnTermination(); // the new home watches for it
        }
    }
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_LOCATION_FORGET` when a file's home node deletes it.
 *
 * Wire content: `"<path>"`. Runs on the `RemoteListener` thread. Forgets the home mapping if it
 * still points to the sender, and evicts any deletable cached local replica (leaving open
 * unlinked descriptors intact).
 *
 * @param request Decoded remote forget broadcast whose content is the removed virtual path.
 */
inline void remote_location_forget_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, path=%s)", request.get_source().c_str(),
              request.get_content());
    const std::filesystem::path path(request.get_content());
    if (!home_node_service->forget(path, request.get_source())) {
        return;
    }
    // Drop what this server kept of the file, such as data read from it, so that a new file of the
    // same name does not find it. A file still open here keeps it, as an unlinked file does.
    if (const auto c_file = storage_manager->tryGet(path);
        c_file && !c_file->get().isDirectory() && c_file->get().deletable()) {
        storage_manager->remove(path);
        storage_manager->removeLocalDirectoryEntry(path);
    }
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_LOCATION_QUERY` asking whether this server is the home of
 * a path.
 *
 * Wire content: `"<query_id> <path>"`. Runs on the `RemoteListener` thread and immediately
 * replies with `CAPIO_SERVER_REQUEST_LOCATION_ANSWER` via `HomeNodeService::answerQuery()`.
 *
 * @param request Decoded location query from a peer server.
 */
inline void remote_location_query_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    long query_id;
    int path_start = 0;
    if (sscanf(request.get_content(), "%ld %n", &query_id, &path_start) < 1 || path_start == 0) {
        LOG("malformed location query");
        return;
    }
    home_node_service->answerQuery(query_id, request.get_content() + path_start,
                                   request.get_source());
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_LOCATION_ANSWER` replying to an earlier `lookup()`.
 *
 * Wire content: `"<query_id> <holds> <path>"`, where `<holds>` is `1` if the sender is the home
 * node and `0` otherwise. Runs on the `RemoteListener` thread and wakes any worker thread blocked
 * in `HomeNodeService::lookup()` via `HomeNodeService::receiveAnswer()`.
 *
 * @param request Decoded location answer from a queried peer server.
 */
inline void remote_location_answer_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    long query_id;
    int holds;
    if (sscanf(request.get_content(), "%ld %d", &query_id, &holds) < 2) {
        LOG("malformed location answer");
        return;
    }
    home_node_service->receiveAnswer(query_id, holds != 0, request.get_source());
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_UNLINK` on the file's home node.
 *
 * Wire content: `"<id> <path>"`, where `<id>` is a `RemoteReplies` correlation ID or `-1` for a
 * fire-and-forget replacement drop (when another file is renamed onto `<path>`). Runs on the
 * `RemoteListener` thread and replies with `CAPIO_SERVER_REQUEST_UNLINK_REPLY` when `<id> >= 0`.
 *
 * @param request Decoded remote unlink request from a peer server.
 */
inline void remote_unlink_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    int tid, path_start = 0;
    if (sscanf(request.get_content(), "%d %n", &tid, &path_start) < 1 || path_start == 0) {
        LOG("malformed unlink request");
        return;
    }
    const std::filesystem::path path(request.get_content() + path_start);
    const bool is_home = home_node_service->isHomeNode(path);
    if (tid < 0) { // another file was renamed onto this name: no reply
        if (is_home) {
            if (const auto c_file = storage_manager->resolve(path, false)) {
                c_file->get().dropAsReplaced();
            }
        }
        return;
    }
    const auto c_file = is_home ? storage_manager->tryGet(path) : std::nullopt;
    if (c_file) {
        c_file->get().unlink(-1); // the home: nobody to answer here
    }
    const long result = c_file ? 0 : -1;
    const std::string message =
        server_request(CAPIO_SERVER_REQUEST_UNLINK_REPLY, path, tid, result);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), request.get_source());
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_UNLINK_REPLY` on the client's server.
 *
 * Wire content: `"<id> <result> <path>"`. Runs on the `RemoteListener` thread, resolves `<id>`
 * via `RemoteReplies::arrived()`, and wakes the blocked local client with `<result>` (or `-1` if
 * the result field is missing).
 *
 * @param request Decoded remote unlink reply from the home node.
 */
inline void remote_unlink_reply_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    int id;
    long result;
    const int fields = sscanf(request.get_content(), "%d %ld", &id, &result);
    if (fields < 1) {
        LOG("malformed unlink reply");
        return; // no client to answer
    }
    const auto tid = remote_replies->arrived(id);
    if (!tid) {
        return;
    }
    // Nobody confirmed the unlink: the client is told the file does not exist
    client_manager->replyToClient(*tid, fields == 2 ? result : -1);
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_TRUNCATE` on the file's home node.
 *
 * Wire content: `"<id> <path>"`, where `<id>` is a `RemoteReplies` correlation ID or `-1` when no
 * reply is expected. Runs on the `RemoteListener` thread, truncates the local `CapioFile`, and
 * replies with `CAPIO_SERVER_REQUEST_TRUNCATE_REPLY` when `<id> >= 0`.
 *
 * @param request Decoded remote truncate request from a peer server.
 */
inline void remote_truncate_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    int tid, path_start = 0;
    if (sscanf(request.get_content(), "%d %n", &tid, &path_start) < 1 || path_start == 0) {
        LOG("malformed truncate request");
        return;
    }
    const std::filesystem::path path(request.get_content() + path_start);
    const bool is_home = home_node_service->isHomeNode(path);
    const auto c_file  = is_home ? storage_manager->tryGet(path) : std::nullopt;
    if (tid < 0) {
        if (c_file) {
            c_file->get().truncate();
        }
        return;
    }
    if (c_file) {
        c_file->get().truncate();
    }
    const long result = c_file ? 0 : -1;
    const std::string message =
        server_request(CAPIO_SERVER_REQUEST_TRUNCATE_REPLY, path, tid, result);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), request.get_source());
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_TRUNCATE_REPLY` on the client's server.
 *
 * Wire content: `"<id> <result> <path>"`. Runs on the `RemoteListener` thread, resolves `<id>`
 * via `RemoteReplies::arrived()`, and wakes the blocked local client with `<result>` (or `-1` if
 * omitted).
 *
 * @param request Decoded remote truncate reply from the home node.
 */
inline void remote_truncate_reply_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    int id;
    long result;
    const int fields = sscanf(request.get_content(), "%d %ld", &id, &result);
    if (fields < 1) {
        LOG("malformed truncate reply");
        return;
    }
    const auto tid = remote_replies->arrived(id);
    if (!tid) {
        return;
    }
    client_manager->replyToClient(*tid, fields == 2 ? result : -1);
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_RENAME` on the source file's home node.
 *
 * Wire content: `"<id> <old_size> <old_path><new_path>"`, where `<new_path>` is empty if the file
 * is renamed outside `CAPIO_DIR`. Runs on the `RemoteListener` thread, executes the rename on the
 * home `CapioFile`, and sends `CAPIO_SERVER_REQUEST_RENAME_REPLY` back to the requester.
 *
 * @param request Decoded remote rename request from a peer server.
 */
inline void remote_rename_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    int tid, path_start = 0;
    std::size_t old_size;
    if (sscanf(request.get_content(), "%d %zu %n", &tid, &old_size, &path_start) < 2 ||
        path_start == 0) {
        LOG("malformed rename request");
        return;
    }
    const std::string paths(request.get_content() + path_start);
    if (paths.size() < old_size) {
        LOG("the paths are cut");
        return;
    }
    const std::filesystem::path oldpath = paths.substr(0, old_size);
    const std::filesystem::path newpath = paths.substr(old_size);
    long result                         = 1;
    if (home_node_service->isHomeNode(oldpath)) {
        if (const auto c_file = storage_manager->tryGet(oldpath)) {
            c_file->get().rename(-1, newpath);
            result = 0;
        }
    }
    const std::string message =
        server_request(CAPIO_SERVER_REQUEST_RENAME_REPLY, oldpath.native() + newpath.native(), tid,
                       result, oldpath.native().size());
    backend->send_request(message.c_str(), static_cast<int>(message.size()), request.get_source());
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_RENAME_REPLY` on the client's server.
 *
 * Wire content: `"<id> <result> <old_size> <old_path><new_path>"`. Runs on the `RemoteListener`
 * thread, resolves `<id>` via `RemoteReplies::arrived()`, updates any local replica with
 * `CapioFile::finishRename()`, and wakes the blocked local client.
 *
 * @param request Decoded remote rename reply from the home node.
 */
inline void remote_rename_reply_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    int id, path_start = 0;
    long result;
    std::size_t old_size;
    const int fields =
        sscanf(request.get_content(), "%d %ld %zu %n", &id, &result, &old_size, &path_start);
    if (fields < 1) {
        LOG("malformed rename reply");
        return; // no client to answer
    }
    const auto tid = remote_replies->arrived(id);
    if (!tid) {
        return;
    }
    const std::string paths(fields == 3 && path_start != 0 ? request.get_content() + path_start
                                                           : "");
    if (fields < 3 || path_start == 0 || paths.size() < old_size) {
        LOG("malformed rename reply");
        // Nobody confirmed the rename: the client is told the file does not exist
        client_manager->replyToClient(*tid, 1);
        return;
    }
    const std::filesystem::path oldpath = paths.substr(0, old_size);
    const std::filesystem::path newpath = paths.substr(old_size);
    if (const auto c_file = storage_manager->tryGet(oldpath)) {
        c_file->get().finishRename(*tid, result, newpath);
    } else {
        client_manager->replyToClient(*tid, result); // dropped here meanwhile
    }
}

/**
 * @brief Spawn a `ThreadManager` waiter polling CAPIO-CL until @p path is committed, removed, or
 * the server stops.
 *
 * Used for files created or written by remote producers where commit may occur via an external
 * CAPIO-CL rule (such as `on_termination`) without an explicit close message. Acquires a
 * `CapioFileGuard` on each poll iteration and releases it before sleeping.
 *
 * @param path Virtual path of the file held on this home node.
 */
inline void watch_commit(const std::filesystem::path &path) {
    thread_manager().startWaiter(thread_name("commit", path, backend->get_node_name(), "CAPIO-CL"),
                                 [path] {
                                     // CAPIO-CL tells nothing when a file is committed: it is
                                     // asked, until the file is committed, removed, or the server
                                     // stops
                                     auto backoff = thread_manager().pollBackoff();
                                     while (!thread_manager().stopped()) {
                                         auto guarded_file = storage_manager->createFileGuard(path);
                                         if (!guarded_file) {
                                             return;
                                         }
                                         if (guarded_file->file().isCommitted()) {
                                             guarded_file->reset();
                                             return; // by its close
                                         }
                                         if (CapioCLEngine::get().isCommitted(path)) {
                                             guarded_file->file().setCommitted();
                                             guarded_file->file().dump();
                                             guarded_file->reset();
                                             return;
                                         }
                                         guarded_file->reset();
                                         backoff.wait();
                                     }
                                 });
}

/**
 * @brief Register directory entry creation on the first remote create/write to @p path and start
 * `watch_commit()` if this call claimed creation.
 * @param path Virtual path of the file on this home node.
 * @param c_file Local `CapioFile` representing @p path.
 */
inline void remote_file_created(const std::filesystem::path &path, CapioFile &c_file) {
    if (c_file.claimCreation(-1)) {
        watch_commit(path);
    }
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_CREATE` when a remote producer creates a file whose home is
 * this server.
 *
 * Wire content: `"<path>"`. Runs on the `RemoteListener` thread and ensures the `CapioFile`
 * exists, is listed in its parent directory, and is watched for commit.
 *
 * @param request Decoded remote creation request whose content is the virtual file path.
 */
inline void remote_create_handler(const RemoteRequest &request) {
    const std::filesystem::path path(request.get_content());
    START_LOG(gettid(), "call(source=%s, path=%s)", request.get_source().c_str(), path.c_str());
    const auto existing = storage_manager->tryGet(path);
    remote_file_created(path, existing ? existing->get() : storage_manager->addFile(path));
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_WRITE` when a remote producer forwards written bytes to this
 * home node.
 *
 * Wire content: `"<offset> <nbytes> <path>"`, followed by `<nbytes>` of binary file data received
 * via `CapioFile::read()` (`Backend::recv_file()`). Runs on the `RemoteListener` thread.
 *
 * @param request Decoded remote write request from the producing peer server.
 */
inline void remote_write_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    off64_t offset, nbytes;
    int path_start = 0;
    if (sscanf(request.get_content(), "%ld %ld %n", &offset, &nbytes, &path_start) < 2 ||
        path_start == 0 || nbytes <= 0) {
        LOG("malformed write");
        return;
    }
    const std::filesystem::path path(request.get_content() + path_start);
    const auto existing = storage_manager->tryGet(path);
    CapioFile &c_file   = existing ? existing->get() : storage_manager->addFile(path);
    c_file.createBuffer(path, true);
    c_file.read(request.get_source(), offset, nbytes);
    remote_file_created(path, c_file);
    c_file.markModified();
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_CLOSE` when a remote producer closes a file whose home is
 * this server.
 *
 * Wire content: `"<path>"`. Runs on the `RemoteListener` thread, records the remote close without
 * disturbing local open-descriptor counts, and commits/dumps the file if its CAPIO-CL commit rule
 * is `ON_CLOSE` and the required close count is reached.
 *
 * @param request Decoded remote close notification whose content is the virtual file path.
 */
inline void remote_close_handler(const RemoteRequest &request) {
    const std::filesystem::path path(request.get_content());
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    const auto existing = storage_manager->tryGet(path);
    if (!existing) {
        LOG("file was removed");
        return;
    }
    CapioFile &c_file = existing->get();
    c_file.open(); // the close of the other server: it leaves the descriptors open here alone
    c_file.close();
    if (CapioCLEngine::get().getCommitRule(path) == capiocl::commitRules::ON_CLOSE &&
        c_file.closed()) {
        c_file.setCommitted();
        c_file.dump();
    }
}

#endif // CAPIO_SERVER_REMOTE_HANDLERS_LOCATION_HPP
