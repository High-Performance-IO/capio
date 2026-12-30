/**
 * @file capio_server.cpp
 * @brief Entrypoint, global manager definitions, and startup sequence for the `capio_server`
 * daemon.
 */
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <list>
#include <memory>
#include <semaphore.h>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "capiocl.hpp"
#include "capiocl/engine.h"
#include "capiocl/parser.h"
#include "utils/capiocl_adapter.hpp"

#include "client-manager/manager.hpp"
#include "client-manager/request.hpp"
#include "common/requests.hpp"
#include "control/dispatcher.hpp"
#include "control/service.hpp"
#include "remote/backend.hpp"
#include "remote/discovery.hpp"
#include "storage/file/file.hpp"
#include "utils/common.hpp"
#include "utils/fs_root.hpp"
#include "utils/thread_manager.hpp"
#include "utils/types.hpp"

// Global subsystem pointers declared and documented in utils/server_state.hpp.
ClientManager *client_manager;
ControlService *control_service = nullptr;
StorageManager *storage_manager;
FsStorageManager *fs_storage_manager;
Backend *backend;
DiscoveryService *discovery_service;
HomeNodeService *home_node_service;
RemoteReplies *remote_replies;

#include "remote/home_node_service.hpp"
#include "remote/remote_replies.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/signals.hpp"

#include "remote/listener.hpp"

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

/**
 * @brief Process-wide CAPIO-CL engine instance.
 *
 * Defined here so that other server components access it through the read-only
 * `CapioCLEngine::get()` accessor, preventing unintended mutations outside startup and
 * file-system monitor initialization.
 */
capiocl::engine::Engine *capio_cl_engine;
const capiocl::engine::Engine &CapioCLEngine::get() { return *capio_cl_engine; }

/**
 * @brief Initialize configuration, backend, managers, signal handling, and worker threads.
 *
 * Startup sequence:
 * 1. Parses CLI/YAML/environment configuration via `RuntimeConfiguration::initialize()`.
 * 2. Creates the CAPIO-CL engine, peer discovery service, and communication backend.
 * 3. Validates and creates the optional `ControlService` early before opening shared memory.
 * 4. Instantiates `HomeNodeService`, `RemoteReplies`, `StorageManager`, `FsStorageManager`, and
 *    `ClientManager`, then wires `ControlDispatcher` when control is enabled.
 * 5. Installs signal handlers, masks termination signals while handshaking peer servers and
 *    spawning `ClientRequestManager::start` and `RemoteListener::run`, creates the local `"/"`
 *    directory, and joins the worker threads.
 *
 * @param argc command-line argument count
 * @param argv command-line argument vector
 * @return `0` on clean exit
 */
int main(int argc, char **argv) {

    // --genconf and --print-config write a configuration file to the standard output
    bool prints_only_text = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument = argv[i];
        prints_only_text |= argument == "--genconf" || argument == "--print-config" ||
                            argument == "-h" || argument == "--help";
    }
    if (!prints_only_text) {
        for (const auto line : CAPIO_LOG_SERVER_BANNER) {
            CALF_PRINT("%s", line);
        }
    }

    RuntimeConfiguration::initialize(argc, argv);
    thread_manager().setMaxPollInterval(RuntimeConfiguration::get().getMaxPollInterval());

    START_LOG(gettid(), "call()");
    capio_cl_engine = RuntimeConfiguration::get().createCapioClEngine();

    UPDATE_CALF_WORKFLOW_NAME(capio_cl_engine->getWorkflowName());

    capio_cl_engine->print();

    select_discovery_service();
    select_backend(argc, argv);

    // Optional: when it is off, nothing of it is made. Without its token the server stops here,
    // before it makes its shared memory or connects to another one
    if (RuntimeConfiguration::get().getControlEnabled()) {
        try {
            ControlService::make();
        } catch (const std::exception &error) {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Control service failed: %s", error.what());
            delete backend; // it ends the threads of MTCL, and leaves the tailnet
            exit(EXIT_FAILURE);
        }
    }

    HomeNodeService::make(RuntimeConfiguration::get());
    RemoteReplies::make();

    StorageManager::make();
    FsStorageManager::make();
    ClientManager::make();

    // The request components need the managers, so they are made only after those managers exist.
    // ControlService was made above only to validate the optional control configuration early.
    if (control_service != nullptr) {
        control_service->setDispatcher(std::make_unique<ControlDispatcher>(
            *backend, *client_manager, *storage_manager, *home_node_service, thread_manager(),
            RuntimeConfiguration::get(), *capio_cl_engine, fs_root(),
            RuntimeConfiguration::get().getControlRelayTimeout(), control_service->startTime()));
    }

    setup_signal_handlers();

    // The termination signals must reach only this thread, which only waits, and never one in the
    // middle of a request (see sig_term_handler). Every thread of the server starts in this scope,
    // also the ones the handshake starts (the discovery of MTCL), so each inherits a mask with
    // those signals masked. A signal that arrives meanwhile stays pending, and this thread
    // receives it when the scope ends.
    std::thread requests_thread, remote_listener_thread;
    {
        const TerminationSignalMasker masker;
        backend->handshake_servers();

        // "/" is the CAPIO_DIR of the clients: an empty directory, local to every server. It
        // exists before the first request, of a client or of another server.
        storage_manager->createDirectory(getpid(), "/");

        if (control_service != nullptr) {
            control_service->start();
        }

        // The handshake is over: the other servers can be listened to
        requests_thread = std::thread(ClientRequestManager::start);
        LOG("client requests thread started");
        remote_listener_thread = std::thread(RemoteListener::run);
        LOG("remote listener thread started");
    }
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_STATUS, "Server instance successfully started!");
    requests_thread.join();
    remote_listener_thread.join();

    return 0;
}
