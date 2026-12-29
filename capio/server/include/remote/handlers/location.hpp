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

// Requests of the HomeNodeService. The path (or the paths) is always the last field and the rest
// of the request, so that it may hold spaces.

/// Another server created the file, and is its home: "<path>"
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

/// Another server removed a file it was home of: "<path>"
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

/// Another server asks whether this one holds a file: "<query id> <path>"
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

/// Another server answers a query of this one: "<query id> <1 if it holds the file, 0 if not>
/// <path>"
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

/// Another server asks this one, the home, to unlink a file: "<id> <path>", where the id is -1
/// if no reply is needed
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

/// The home answers an unlink: "<id> <result> <path>"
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

/// Another server asks this one, the home, to empty a file: "<id> <path>"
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

/// The home answers a truncate: "<id> <result> <path>"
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

/// Another server asks this one, the home, to rename a file: "<id> <old size> <old path><new
/// path>", with no new path if the file leaves CAPIO_DIR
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

/// The home answers a rename: "<id> <result> <old size> <old path><new path>"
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

/// Commit a file held here when CAPIO-CL says it was committed elsewhere. CAPIO-CL has no
/// notification, so a waiter polls it.
/// @param path virtual path of the file to watch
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

/// The first write of a file held here, made on another server or here: this server lists it and
/// watches for its commit
inline void remote_file_created(const std::filesystem::path &path, CapioFile &c_file) {
    if (c_file.claimCreation(-1)) {
        watch_commit(path);
    }
}

/// A producer on another server created a file this server holds: "<path>"
inline void remote_create_handler(const RemoteRequest &request) {
    const std::filesystem::path path(request.get_content());
    START_LOG(gettid(), "call(source=%s, path=%s)", request.get_source().c_str(), path.c_str());
    const auto existing = storage_manager->tryGet(path);
    remote_file_created(path, existing ? existing->get() : storage_manager->addFile(path));
}

/// A producer on another server wrote to a file this server holds: "<offset> <size> <path>",
/// followed by the data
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

/// A producer on another server closed a file this server holds, which counts the close and
/// commits the file if its rule is on_close and all closes happened: "<path>"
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
