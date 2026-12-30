/**
 * @file server_state.hpp
 * @brief Extern declarations for the CAPIO server's process-wide subsystem pointers.
 *
 * Declares the shared subsystem globals once using forward declarations so callers only include
 * the headers of the subsystems they actually dereference. Definitions live in `capio_server.cpp`
 * and in the server unit-test `main`; each subsystem's startup `make()` factory (or selection
 * helper) assigns its pointer during initialization. The CAPIO-CL engine is intentionally excluded:
 * regular server code accesses it read-only via CapioCLEngine::get(), while only code that mutates
 * the engine declares the writable `capio_cl_engine` pointer separately.
 */
#ifndef CAPIO_SERVER_UTILS_SERVER_STATE_HPP
#define CAPIO_SERVER_UTILS_SERVER_STATE_HPP

class Backend;
class ClientManager;
class ControlService;
class DiscoveryService;
class FsStorageManager;
class HomeNodeService;
class RemoteReplies;
class StorageManager;

extern Backend *backend;                     ///< Inter-server communication backend.
extern ClientManager *client_manager;        ///< Connected clients, history, and IPC channels.
extern ControlService *control_service;      ///< Optional control service, or `nullptr` when off.
extern DiscoveryService *discovery_service;  ///< Peer server discovery service.
extern FsStorageManager *fs_storage_manager; ///< File-system-variant commit and descriptor state.
extern HomeNodeService *home_node_service;   ///< Home-node lookup and caching service.
extern RemoteReplies *remote_replies;        ///< Registry of clients awaiting peer replies.
extern StorageManager *storage_manager;      ///< In-memory-variant file storage and descriptors.

#endif // CAPIO_SERVER_UTILS_SERVER_STATE_HPP
