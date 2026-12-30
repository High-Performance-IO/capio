/**
 * @file directory.hpp
 * @brief Server-to-server handlers for updating directory listings on a directory's home node (or
 * the shared root directory).
 *
 * Both handlers run synchronously on the `RemoteListener` thread and accept the full virtual path
 * as the entire request content so paths containing spaces are preserved.
 */
#ifndef CAPIO_SERVER_REMOTE_HANDLERS_DIRECTORY_HPP
#define CAPIO_SERVER_REMOTE_HANDLERS_DIRECTORY_HPP

#include "calf/StlLogger.h"
#include "remote/backend.hpp"
#include "storage/manager.hpp"

/// @brief Global storage manager instance declared in `utils/server_state.hpp`.
extern StorageManager *storage_manager;

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_ADD` when a peer server creates a file
 * inside a directory whose home is this server (or inside `/`).
 *
 * Wire content: `"<path>"`. Runs on the `RemoteListener` thread.
 *
 * @param request Decoded remote request whose content is the created file's virtual path.
 */
inline void remote_directory_entry_add_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, path=%s)", request.get_source().c_str(),
              request.get_content());
    storage_manager->addRemoteDirectoryEntry(request.get_content());
}

/**
 * @brief Handle `CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_REMOVE` when a peer server removes a file
 * from a directory whose home is this server (or from `/`).
 *
 * Wire content: `"<path>"`. Updates only this server's local directory listing (the sender
 * notifies any other replicas). Runs on the `RemoteListener` thread.
 *
 * @param request Decoded remote request whose content is the removed file's virtual path.
 */
inline void remote_directory_entry_remove_handler(const RemoteRequest &request) {
    START_LOG(gettid(), "call(source=%s, path=%s)", request.get_source().c_str(),
              request.get_content());
    storage_manager->removeLocalDirectoryEntry(request.get_content());
}

#endif // CAPIO_SERVER_REMOTE_HANDLERS_DIRECTORY_HPP
