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
 * @brief Serve a stat using a guarded file
 * @param c_file file to describe
 * @param dest destination server
 * @param source_tid client thread on the requesting server
 */
inline void serve_remote_stat(const CapioFile &c_file, const std::string &dest, int source_tid) {
    START_LOG(gettid(), "call(path=%s, dest=%s, source_tid%d)", c_file.path().c_str(), dest.c_str(),
              source_tid);

    serve_remote_stat_request(c_file.path(), source_tid, c_file.getStat(), dest);
}

/**
 * @brief Resolve a path and serve its stat
 * @param path virtual path of the file
 * @param dest destination server
 * @param source_tid client thread on the requesting server
 */
inline void serve_remote_stat(const std::filesystem::path &path, const std::string &dest,
                              int source_tid) {
    serve_remote_stat(storage_manager->get(path), dest, source_tid);
}

/**
 * @brief Wait for the commit of a path and serve its stat
 * @param path virtual path of the file
 * @param source_tid client thread on the requesting server
 * @param dest destination server
 */
inline void wait_for_completion(const std::filesystem::path &path, int source_tid,
                                const std::string &dest) {
    START_LOG(gettid(), "call(path=%s, source_tid=%d, dest=%s)", path.c_str(), source_tid,
              dest.c_str());

    auto waiter = storage_manager->createWaiterGuard(path);
    if (!waiter) {
        struct stat missing{};
        missing.st_size = -1;
        serve_remote_stat_request(path, source_tid, missing, dest);
        return;
    }
    waiter->waitForCommit();
    waiter->reset();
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
 * @brief Start a waiter that serves the stat of a path
 * @param path virtual path of the file
 * @param source_tid client thread on the requesting server
 * @param dest destination server
 */
inline void start_wait_for_completion(const std::filesystem::path &path, int source_tid,
                                      const std::string &dest) {
    auto waiter = storage_manager->createWaiterGuard(path);
    if (!waiter) {
        struct stat missing{};
        missing.st_size = -1;
        serve_remote_stat_request(path, source_tid, missing, dest);
        return;
    }
    thread_manager().startWaiter(thread_name("stat", path, dest, "its commit"),
                                 [path, waiter = std::move(*waiter), source_tid, dest]() mutable {
                                     waiter.waitForCommit();
                                     waiter.reset();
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
 * @brief Serve a stat of another server, waiting for commit when needed
 * @param source_tid client thread on the requesting server
 * @param path virtual path of the file
 * @param dest destination server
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

/// "<id> <path>", where the id is for the reply
inline void remote_stat_handler(const RemoteRequest &request) {
    int tid, path_start = 0;
    if (sscanf(request.get_content(), "%d %n", &tid, &path_start) < 1 || path_start == 0) {
        return;
    }
    handle_remote_stat(tid, request.get_content() + path_start, request.get_source());
}

/// "<id> <size> <mode> <uid> <gid> <access time> <modification time> <change time> <path>"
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

/// Another server changed the permissions or the owner of a file this one holds: "<mode> <uid>
/// <gid> <path>"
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
