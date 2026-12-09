#ifndef CAPIO_SERVER_REMOTE_HANDLERS_LOCATION_HPP
#define CAPIO_SERVER_REMOTE_HANDLERS_LOCATION_HPP

#include <cstdio>

#include "calf/StlLogger.h"
#include "client-manager/client_manager.hpp"
#include "remote/backend.hpp"
#include "remote/home_node_service.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/server_state.hpp"

// Requests of the HomeNodeService. The path (or the paths) is always the last field and the rest
// of the request, so that it may hold spaces.

/// Another server created the file, and is its home: "<path>"
inline void remote_location_announce_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, path=%s)", request.get_source().c_str(),
              request.get_content());
    const std::filesystem::path path(request.get_content());
    const auto c_file = storage_manager->tryGet(path);
    if (!c_file || c_file->get().isDirectory() ||
        home_node_service->getHome(path) != backend->get_node_name()) {
        home_node_service->learn(path, request.get_source());
        return;
    }
    // Both servers created the file before hearing from each other: only one keeps it, and gets
    // what the other one wrote
    if (home_node_service->settleConflict(path, request.get_source())) {
        storage_manager->removeFromDirectory(path);
        const auto sectors = c_file->get().getSectors();
        if (sectors.empty()) {
            home_node_service->forwardData(path, c_file->get(), 0, 0); // only creates the file
        }
        for (const auto &[start, end] : sectors) {
            home_node_service->forwardData(path, c_file->get(), start, end);
        }
        if (c_file->get().isCommitted()) {
            CapioCLEngine::get().setCommitted(path); // the new home watches for it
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
        storage_manager->removeFromDirectory(path);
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

/// Another server asks this one, the home, to unlink a file: "<tid> <path>"
inline void remote_unlink_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    int tid, path_start = 0;
    if (sscanf(request.get_content(), "%d %n", &tid, &path_start) < 1 || path_start == 0) {
        LOG("malformed unlink request");
        return;
    }
    home_node_service->serveUnlink(tid, request.get_content() + path_start, request.get_source());
}

/// The home answers an unlink: "<tid> <result> <path>"
inline void remote_unlink_reply_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    int tid;
    long result;
    if (sscanf(request.get_content(), "%d %ld", &tid, &result) != 2) {
        LOG("malformed unlink reply");
        return;
    }
    client_manager->replyToClient(tid, result);
}

/// Another server asks this one, the home, to rename a file: "<tid> <old size> <old path><new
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
    home_node_service->serveRename(tid, paths.substr(0, old_size), paths.substr(old_size),
                                   request.get_source());
}

/// The home answers a rename: "<tid> <result> <old size> <old path><new path>"
inline void remote_rename_reply_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    int tid, path_start = 0;
    long result;
    std::size_t old_size;
    if (sscanf(request.get_content(), "%d %ld %zu %n", &tid, &result, &old_size, &path_start) < 3 ||
        path_start == 0) {
        LOG("malformed rename reply");
        return;
    }
    const std::string paths(request.get_content() + path_start);
    if (paths.size() < old_size) {
        LOG("the paths are cut");
        return;
    }
    HomeNodeService::completeRename(tid, result, paths.substr(0, old_size), paths.substr(old_size));
}

/// A producer on another server wrote to, or created, a file this server holds: "<offset> <size>
/// <path>", followed by the data if the size is not 0
inline void remote_write_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    off64_t offset, nbytes;
    int path_start = 0;
    if (sscanf(request.get_content(), "%ld %ld %n", &offset, &nbytes, &path_start) < 2 ||
        path_start == 0) {
        LOG("malformed write");
        return;
    }
    home_node_service->receiveData(request.get_content() + path_start, request.get_source(), offset,
                                   nbytes);
}

/// A producer on another server closed a file this server holds: "<path>"
inline void remote_close_handler(const RemoteRequest &request) {
    HomeNodeService::receiveClose(request.get_content());
}

#endif // CAPIO_SERVER_REMOTE_HANDLERS_LOCATION_HPP
