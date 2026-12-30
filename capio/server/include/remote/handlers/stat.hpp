/**
 * @file stat.hpp
 * @brief Server-to-server handlers for remote `stat` queries/replies and attribute updates
 * (`chmod`/`chown` via `CAPIO_SERVER_REQUEST_SETATTR`).
 *
 * On the home node, `remote_stat_handler()` replies immediately on the `RemoteListener` thread
 * when the file is already committed or firable; otherwise `start_wait_for_completion()` acquires
 * a `CapioFileGuard` and waits for commit on a `ThreadManager` worker thread. On the requesting
 * server, `remote_stat_reply_handler()` runs on the `RemoteListener` thread, caches the received
 * `struct stat` in any local replica, and wakes the blocked client via `RemoteReplies`.
 */
#ifndef CAPIO_SERVER_REMOTE_HANDLERS_STAT_HPP
#define CAPIO_SERVER_REMOTE_HANDLERS_STAT_HPP

#include <utility>

#include "calf/StlLogger.h"
#include "client-manager/manager.hpp"
#include "remote/backend.hpp"
#include "remote/remote_replies.hpp"
#include "remote/requests.hpp"
#include "storage/manager.hpp"
#include "utils/common.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

/**
 * @brief Send a `CAPIO_SERVER_REQUEST_STAT_REPLY` using a `CapioFile` kept alive by the caller.
 * @param c_file File to describe on its home node.
 * @param dest Node name of the requesting peer server.
 * @param source_tid `RemoteReplies` correlation ID echoed back to @p dest.
 */
inline void serve_remote_stat(const CapioFile &c_file, const std::string &dest, int source_tid) {
    START_LOG(gettid(), "call(path=%s, dest=%s, source_tid%d)", c_file.path().c_str(), dest.c_str(),
              source_tid);

    serve_remote_stat_request(c_file.path(), source_tid, c_file.getStat(), dest);
}

/**
 * @brief Resolve @p path in `StorageManager` and send its `struct stat` to @p dest.
 * @param path Virtual path of the file on this home node.
 * @param dest Node name of the requesting peer server.
 * @param source_tid `RemoteReplies` correlation ID echoed back to @p dest.
 */
inline void serve_remote_stat(const std::filesystem::path &path, const std::string &dest,
                              int source_tid) {
    serve_remote_stat(storage_manager->get(path), dest, source_tid);
}

/**
 * @brief Synchronously wait for @p path to commit under a `CapioFileGuard`, then send its `struct
 * stat` (or `st_size = -1` if removed) to @p dest.
 * @param path Virtual path of the file on this home node.
 * @param source_tid `RemoteReplies` correlation ID echoed back to @p dest.
 * @param dest Node name of the requesting peer server.
 */
inline void wait_for_completion(const std::filesystem::path &path, int source_tid,
                                const std::string &dest) {
    START_LOG(gettid(), "call(path=%s, source_tid=%d, dest=%s)", path.c_str(), source_tid,
              dest.c_str());

    auto guarded_file = storage_manager->createFileGuard(path);
    if (!guarded_file) {
        struct stat missing{};
        missing.st_size = -1;
        serve_remote_stat_request(path, source_tid, missing, dest);
        return;
    }
    guarded_file->waitForCommit();
    guarded_file->reset();
    LOG("File %s has been completed. serving stats data", path.c_str());
    const auto file = storage_manager->tryGet(path);
    if (!file) {
        struct stat missing{};
        missing.st_size = -1;
        serve_remote_stat_request(path, source_tid, missing, dest);
        return;
    }
    serve_remote_stat(file->get(), dest, source_tid);
}

/**
 * @brief Acquire a `CapioFileGuard` and spawn a `ThreadManager` waiter that waits for @p path to
 * commit before sending `CAPIO_SERVER_REQUEST_STAT_REPLY` to @p dest.
 *
 * Replies immediately with `st_size = -1` if the file disappears before or during the wait.
 *
 * @param path Virtual path of the file on this home node.
 * @param source_tid `RemoteReplies` correlation ID echoed back to @p dest.
 * @param dest Node name of the requesting peer server.
 */
inline void start_wait_for_completion(const std::filesystem::path &path, int source_tid,
                                      const std::string &dest) {
    auto guarded_file = storage_manager->createFileGuard(path);
    if (!guarded_file) {
        struct stat missing{};
        missing.st_size = -1;
        serve_remote_stat_request(path, source_tid, missing, dest);
        return;
    }
    thread_manager().startWaiter(
        thread_name("stat", path, dest, "its commit"),
        [path, guarded_file = std::move(*guarded_file), source_tid, dest]() mutable {
            guarded_file.waitForCommit();
            guarded_file.reset();
            if (thread_manager().stopped()) {
                return;
            }
            const auto file = storage_manager->tryGet(path);
            if (!file) {
                struct stat missing{};
                missing.st_size = -1;
                serve_remote_stat_request(path, source_tid, missing, dest);
                return;
            }
            serve_remote_stat(file->get(), dest, source_tid);
        });
}

/**
 * @brief Handle a peer's `CAPIO_SERVER_REQUEST_STAT` on the home node.
 *
 * Runs on the `RemoteListener` thread: serves immediately if the file exists and is committed or
 * firable; otherwise creates a placeholder entry if needed and delegates waiting to
 * `start_wait_for_completion()`.
 *
 * @param source_tid `RemoteReplies` correlation ID echoed back to @p dest.
 * @param path Virtual path to stat.
 * @param dest Node name of the requesting peer server.
 */
inline void handle_remote_stat(int source_tid, const std::filesystem::path &path,
                               const std::string &dest) {
    START_LOG(gettid(), "call(source_tid=%d, path=%s, dest=%s)", source_tid, path.c_str(),
              dest.c_str());

    const auto c_file = storage_manager->tryGet(path);
    if (c_file) {
        LOG("File %s is present on capio file system", path.c_str());
        if (c_file->get().isCommitted() || CapioCLEngine::get().isFirable(path)) {
            LOG("file is complete. serving file");
            serve_remote_stat(c_file->get(), dest, source_tid);
        } else { // wait for completion
            LOG("File is not complete. awaiting completion on different thread. parameters of wait "
                "are: path=%s, source_tid=%d, dest=%s",
                path.c_str(), source_tid, dest.c_str());
            start_wait_for_completion(path, source_tid, dest);
        }
    } else {
        LOG("CAPIO file is not in metadata. checking in globs for files to be created");
        LOG("File is in globs. creating capio_file and starting thread awaiting for future "
            "creation of file");
        storage_manager->addFile(path);
        start_wait_for_completion(path, source_tid, dest);
    }
}

/**
 * @brief Cache a received remote `struct stat` in any local replica of @p path and wake the
 * blocked local client @p source_tid.
 * @param path Virtual path that was stated.
 * @param source_tid Thread ID of the blocked local client.
 * @param statbuf File attributes received from the home node.
 */
inline void handle_remote_stat_reply(const std::filesystem::path &path, int source_tid,
                                     const struct stat &statbuf) {
    START_LOG(gettid(), "call(path=%s, source_tid=%d, size=%ld)", path.c_str(), source_tid,
              statbuf.st_size);

    // The copy kept here may answer the next stat
    if (const auto c_file = storage_manager->tryGet(path)) {
        c_file->get().storeStat(statbuf);
    }
    client_manager->replyToClient(source_tid, statbuf);
}

/**
 * @brief Parse and dispatch `CAPIO_SERVER_REQUEST_STAT` on the `RemoteListener` thread.
 *
 * Wire content: `"<id> <path>"`, where `<id>` is the requester's `RemoteReplies` correlation ID.
 *
 * @param request Decoded remote stat request from a peer server.
 */
inline void remote_stat_handler(const RemoteRequest &request) {
    int tid, path_start = 0;
    if (sscanf(request.get_content(), "%d %n", &tid, &path_start) < 1 || path_start == 0) {
        return;
    }
    handle_remote_stat(tid, request.get_content() + path_start, request.get_source());
}

/**
 * @brief Parse and dispatch `CAPIO_SERVER_REQUEST_STAT_REPLY` on the `RemoteListener` thread.
 *
 * Wire content: `"<id> <size> <mode> <uid> <gid> <atime_ns> <mtime_ns> <ctime_ns> <path>"`.
 * Resolves `<id>` via `RemoteReplies::arrived()` and delivers the reconstructed `struct stat` to
 * the waiting client via `handle_remote_stat_reply()`.
 *
 * @param request Decoded remote stat reply from the file's home node.
 */
inline void remote_stat_reply_handler(const RemoteRequest &request) {
    off64_t size;
    unsigned int mode, uid, gid;
    long long atime, mtime, ctime;
    int id, path_start = 0;
    if (sscanf(request.get_content(), "%d %ld %u %u %u %lld %lld %lld %n", &id, &size, &mode, &uid,
               &gid, &atime, &mtime, &ctime, &path_start) < 8 ||
        path_start == 0) {
        return;
    }
    const auto source_tid = remote_replies->arrived(id);
    if (!source_tid) {
        return;
    }
    struct stat statbuf{};
    statbuf.st_size = size;
    statbuf.st_mode = mode;
    statbuf.st_uid  = uid;
    statbuf.st_gid  = gid;
    statbuf.st_atim = from_nanoseconds(atime);
    statbuf.st_mtim = from_nanoseconds(mtime);
    statbuf.st_ctim = from_nanoseconds(ctime);
    handle_remote_stat_reply(request.get_content() + path_start, *source_tid, statbuf);
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_SETATTR` when a peer changes permissions or ownership of a
 * file held on this home node.
 *
 * Wire content: `"<mode> <uid> <gid> <path>"`. Runs on the `RemoteListener` thread and updates
 * the local `CapioFile` metadata if the file exists.
 *
 * @param request Decoded remote attribute-update request from a peer server.
 */
inline void remote_setattr_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    unsigned int mode, uid, gid;
    int path_start = 0;
    if (sscanf(request.get_content(), "%u %u %u %n", &mode, &uid, &gid, &path_start) < 3 ||
        path_start == 0) {
        LOG("malformed setattr");
        return;
    }
    if (const auto c_file = storage_manager->tryGet(request.get_content() + path_start)) {
        c_file->get().storeAttributes(mode, uid, gid);
    }
}

#endif // CAPIO_SERVER_REMOTE_HANDLERS_STAT_HPP
