#ifndef CAPIO_SERVER_REMOTE_HANDLERS_NAMESPACE_HPP
#define CAPIO_SERVER_REMOTE_HANDLERS_NAMESPACE_HPP

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>

#include "calf/StlLogger.h"
#include "client-manager/client_manager.hpp"
#include "common/requests.hpp"
#include "remote/backend.hpp"
#include "remote/home_node_service.hpp"
#include "storage/manager.hpp"
#include "utils/filesystem.hpp"
#include "utils/server_state.hpp"

/*
 * Unlink and rename in the memory variant. Only the home of a file changes its name or removes it:
 * a server asked to by a client does it itself if it is the home, and otherwise sends the request
 * to the home, whose reply answers the client. The home announces the removal, or the new name, to
 * every server.
 *
 * Thread id -1 stands for no client of this server: the operation was asked by another one.
 */

/**
 * @brief The server that has to unlink or rename @p path, if it is not this one. May ask every
 * other server, so never call it from the remote listener thread.
 */
inline std::optional<std::string> remote_home(const std::filesystem::path &path) {
    auto home = home_node_service->getHome(path);
    if (!home && !storage_manager->tryGet(path)) {
        home = home_node_service->lookup(path);
    }
    if (home && *home != backend->get_node_name()) {
        return home;
    }
    return {};
}

/// @brief Send "<code> <fields><paths>" to @p dest. The paths go last, as they may hold spaces
inline void send_namespace_request(const int code, const std::string &fields,
                                   const std::string &paths, const std::string &dest) {
    char code_str[16];
    snprintf(code_str, sizeof(code_str), "%04d ", code);
    std::string message = code_str + fields + paths;
    message.push_back('\0'); // as for the location requests: both backends then read the same
    backend->send_request(message.c_str(), static_cast<int>(message.size()), dest);
}

/// @brief Ask @p dest, the home of @p path, to unlink it for client @p tid
inline void request_remote_unlink(const int tid, const std::filesystem::path &path,
                                  const std::string &dest) {
    send_namespace_request(CAPIO_SERVER_REQUEST_UNLINK, std::to_string(tid) + " ", path.native(),
                           dest);
}

/// @brief Ask @p dest, the home of @p oldpath, to rename it for client @p tid. An empty @p newpath
/// means that the file leaves CAPIO_DIR
inline void request_remote_rename(const int tid, const std::filesystem::path &oldpath,
                                  const std::filesystem::path &newpath, const std::string &dest) {
    send_namespace_request(CAPIO_SERVER_REQUEST_RENAME,
                           std::to_string(tid) + " " + std::to_string(oldpath.native().size()) +
                               " ",
                           oldpath.native() + newpath.native(), dest);
}

/// @brief A key no virtual path can name (they all start with "/"), for a file that lost its name
/// but may still be open
inline std::string nameless_file_key() {
    static std::atomic<unsigned long> count = 0;
    return "left:" + std::to_string(++count);
}

/**
 * @brief Unlink a file this server holds, unless it is still open.
 * @return the reply to the client: 0, or -1 if this server does not have the file
 */
inline off64_t unlink_local_file(const std::filesystem::path &path) {
    const auto c_file = storage_manager->tryGet(path);
    if (!c_file) {
        return -1;
    }
    if (c_file->get().deletable()) {
        storage_manager->remove(path);
        storage_manager->removeFromDirectory(path);
        home_node_service->remove(path);
    }
    return 0;
}

/**
 * @brief Remove the file a rename replaces, wherever it is. Its name is free afterwards, and the
 * servers that kept data of it drop it.
 */
inline void drop_replaced_file(const std::filesystem::path &path) {
    const auto home = home_node_service->getHome(path);
    if (home && *home != backend->get_node_name()) {
        send_namespace_request(CAPIO_SERVER_REQUEST_UNLINK, "-1 ", path.native(), *home);
        home_node_service->forget(path, *home);
    } else if (home) {
        home_node_service->remove(path);
    }
    if (const auto c_file = storage_manager->tryGet(path)) {
        if (c_file->get().deletable()) {
            storage_manager->remove(path);
        } else {
            storage_manager->rename(path, nameless_file_key());
        }
    }
    storage_manager->removeFromDirectory(path);
}

/**
 * @brief Rename a file this server holds.
 * @return the reply to the client: 0, or 1 if this server does not have the file
 */
inline off64_t rename_local_file(const int tid, const std::filesystem::path &oldpath,
                                 const std::filesystem::path &newpath) {
    if (!storage_manager->tryGet(oldpath)) {
        return 1;
    }
    if (oldpath == newpath) {
        return 0; // it must not be dropped as the file it replaces
    }
    drop_replaced_file(newpath);
    storage_manager->rename(oldpath, newpath);
    // The files produced under the old name are committed under the new one
    if (tid < 0) {
        client_manager->renameProducedFiles(oldpath, newpath);
    } else if (const auto &produced = client_manager->getProducedFiles(tid);
               produced.find(oldpath) != produced.end()) {
        client_manager->removeProducedFile(tid, oldpath);
        client_manager->registerProducedFile(tid, newpath);
    }
    storage_manager->removeFromDirectory(oldpath);
    if (storage_manager->tryGet(get_parent_dir_path(newpath))) {
        storage_manager->updateDirectory(tid, newpath);
    }
    home_node_service->rename(oldpath, newpath);
    return 0;
}

/**
 * @brief A file this server holds leaves CAPIO_DIR: its name goes, the file stays for the
 * descriptors open on it.
 * @return the reply to the client: 0, or 1 if this server does not have the file
 */
inline off64_t leave_local_file(const int tid, const std::filesystem::path &oldpath) {
    if (!storage_manager->tryGet(oldpath)) {
        return 1;
    }
    storage_manager->rename(oldpath, nameless_file_key());
    if (tid < 0) {
        client_manager->forgetProducedFiles(oldpath);
    } else {
        client_manager->removeProducedFile(tid, oldpath);
    }
    storage_manager->removeFromDirectory(oldpath);
    home_node_service->remove(oldpath);
    return 0;
}

/// "<tid> <path>": unlink a file this server holds. Tid -1: the sender renamed another file onto
/// this name, and expects no reply
inline void remote_unlink_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    int tid, path_start = 0;
    if (sscanf(request.get_content(), "%d %n", &tid, &path_start) < 1 || path_start == 0) {
        return;
    }
    const std::filesystem::path path(request.get_content() + path_start);
    const bool is_home = home_node_service->getHome(path) == backend->get_node_name();
    if (tid < 0) {
        if (is_home) {
            drop_replaced_file(path);
        }
        return;
    }
    const off64_t result = is_home ? unlink_local_file(path) : -1;
    send_namespace_request(CAPIO_SERVER_REQUEST_UNLINK_REPLY,
                           std::to_string(tid) + " " + std::to_string(result) + " ", path.native(),
                           request.get_source());
}

/// "<tid> <result> <path>": the home answers an unlink
inline void remote_unlink_reply_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    int tid;
    long result;
    if (sscanf(request.get_content(), "%d %ld", &tid, &result) != 2) {
        return;
    }
    client_manager->replyToClient(tid, result);
}

/// "<tid> <old size> <old path><new path>": rename a file this server holds. No new path: the file
/// leaves CAPIO_DIR
inline void remote_rename_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    int tid, path_start = 0;
    std::size_t old_size;
    if (sscanf(request.get_content(), "%d %zu %n", &tid, &old_size, &path_start) < 2 ||
        path_start == 0) {
        return;
    }
    const std::string names(request.get_content() + path_start);
    if (names.size() < old_size) {
        return;
    }
    const std::filesystem::path oldpath(names.substr(0, old_size));
    const std::filesystem::path newpath(names.substr(old_size));
    off64_t result = 1;
    if (home_node_service->getHome(oldpath) == backend->get_node_name()) {
        result = newpath.empty() ? leave_local_file(-1, oldpath)
                                 : rename_local_file(-1, oldpath, newpath);
    }
    send_namespace_request(CAPIO_SERVER_REQUEST_RENAME_REPLY,
                           std::to_string(tid) + " " + std::to_string(result) + " " +
                               std::to_string(old_size) + " ",
                           names, request.get_source());
}

/// "<tid> <result> <old size> <old path><new path>": the home answers a rename
inline void remote_rename_reply_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, content=%s)", request.get_source().c_str(),
              request.get_content());
    int tid, path_start = 0;
    long result;
    std::size_t old_size;
    if (sscanf(request.get_content(), "%d %ld %zu %n", &tid, &result, &old_size, &path_start) < 3 ||
        path_start == 0) {
        return;
    }
    const std::string names(request.get_content() + path_start);
    if (result == 0 && old_size < names.size()) {
        const std::filesystem::path oldpath(names.substr(0, old_size));
        const std::filesystem::path newpath(names.substr(old_size));
        client_manager->renameProducedFiles(oldpath, newpath);
        // Descriptors open here on the old name follow the file
        if (storage_manager->tryGet(oldpath) && !storage_manager->tryGet(newpath)) {
            storage_manager->rename(oldpath, newpath);
        }
    }
    client_manager->replyToClient(tid, result);
}

#endif // CAPIO_SERVER_REMOTE_HANDLERS_NAMESPACE_HPP
