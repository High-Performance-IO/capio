#ifndef CAPIO_SERVER_REMOTE_LISTENER_HPP
#define CAPIO_SERVER_REMOTE_LISTENER_HPP

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "common/constants.hpp"
#include "remote/backend.hpp"
#include "remote/backend/include.hpp"
#include "remote/handlers/copy_file_range.hpp"
#include "remote/handlers/directory.hpp"
#include "remote/handlers/location.hpp"
#include "remote/handlers/read.hpp"
#include "remote/handlers/stat.hpp"
#include "utils/runtime_configuration.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <string>

typedef void (*CComsHandler_t)(const RemoteRequest &);

static constexpr std::array<CComsHandler_t, CAPIO_SERVER_NR_REQUEST>
build_server_request_handlers_table() {
    std::array<CComsHandler_t, CAPIO_SERVER_NR_REQUEST> _server_request_handlers{0};

    _server_request_handlers[CAPIO_SERVER_REQUEST_READ]            = remote_read_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_READ_REPLY]      = remote_read_reply_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_STAT]            = remote_stat_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_STAT_REPLY]      = remote_stat_reply_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_COPY_FILE_RANGE] = remote_copy_file_range_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_COPY_FILE_RANGE_REPLY] =
        remote_copy_file_range_reply_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_LOCATION_ANNOUNCE] =
        remote_location_announce_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_LOCATION_FORGET] = remote_location_forget_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_LOCATION_QUERY]  = remote_location_query_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_LOCATION_ANSWER] = remote_location_answer_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_UNLINK]          = remote_unlink_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_UNLINK_REPLY]    = remote_unlink_reply_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_RENAME]          = remote_rename_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_RENAME_REPLY]    = remote_rename_reply_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_WRITE]           = remote_write_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_CLOSE]           = remote_close_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_CREATE]          = remote_create_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_SETATTR]         = remote_setattr_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_ADD] =
        remote_directory_entry_add_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_REMOVE] =
        remote_directory_entry_remove_handler;

    return _server_request_handlers;
}

inline void select_backend(int argc, char *argv[]) {
    const auto &configuration = RuntimeConfiguration::get();
    const auto &backend_name  = configuration.getBackendName();
    START_LOG(gettid(), "call(backend_name=%s)", backend_name.c_str());

    if (backend_name.empty() || backend_name == "none") {
        LOG("backend selected: none");
        CALF_PRINT_COLOR(
            CALF_CLI_LEVEL_INFO,
            "Starting CAPIO with default backend (none) as no preferred backend was chosen");
        NoneBackend::make(argc, argv);
        return;
    }

    if (backend_name == "mpi") {
#ifdef CAPIO_HAS_MPI
        LOG("backend selected: mpi");
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Starting CAPIO with MPI backend");
        MPIBackend::make(argc, argv);
        return;
#else
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                         "MPI backend requested, but MPI support is not compiled in");
        exit(EXIT_FAILURE);
#endif
    }

    if (backend_name == "mtcl") {
        LOG("backend selected: MTCL");
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Starting CAPIO with MTCL backend");
        MTCLBackend::make(configuration);
        return;
    }

#ifdef CAPIO_HAS_TAILNET
    if (backend_name == "tailnet") {
#ifdef CAPIO_HAS_LIBTAILSCALE
        LOG("backend selected: tailnet");
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Starting CAPIO with tailnet backend");
        if (configuration.getTailnetControlUrl().empty() ||
            configuration.getTailnetAuthKey().empty()) {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                             "The tailnet backend needs capio.backend.config.tailnet.control_url "
                             "and capio.backend.config.tailnet.auth_key (or CAPIO_TAILNET_AUTHKEY)");
            exit(EXIT_FAILURE);
        }
        // Like the node name of the other backends, the name defaults to the host name
        std::array<char, HOST_NAME_MAX + 1> host{};
        gethostname(host.data(), HOST_NAME_MAX);
        const std::string tailnet_hostname = configuration.getTailnetHostname().empty()
                                                 ? tailnet_hostname_from(host.data())
                                                 : configuration.getTailnetHostname();
        try {
            return new TailnetBackend(
                make_libtailscale_transport(configuration.getTailnetControlUrl(),
                                            configuration.getTailnetAuthKey(),
                                            tailnet_hostname, configuration.getTailnetStateDir()),
                tailnet_hostname, configuration.getTailnetPort());
        } catch (const std::exception &error) {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Tailnet backend failed: %s", error.what());
            exit(EXIT_FAILURE);
        }
#else
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                         "Tailnet backend requested, but libtailscale support is not compiled in "
                         "(build with -DCAPIO_TAILNET_LIBTAILSCALE=ON)");
        exit(EXIT_FAILURE);
#endif
    }
#endif

    if (backend_name == "mpisync") {
#ifdef CAPIO_HAS_MPI
        LOG("backend selected: mpisync");
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Starting CAPIO with MPI (SYNC) backend");
        MPISYNCBackend::make(argc, argv);
        return;
#else
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                         "MPISYNC backend requested, but MPI support is not compiled in");
        exit(EXIT_FAILURE);
#endif
    }

    LOG("Backend %s does not exist in CAPIO. Reverting back to the default backend (none)",
        backend_name.c_str());
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                     "Backend %s does not exist. Reverting to the default backend (none)",
                     backend_name.c_str());
    NoneBackend::make(argc, argv);
}

/// @brief Receives the requests of the other servers, and calls the handler of each one.
class RemoteListener {
    /// @brief Set by stop(), so that run() returns
    static inline std::atomic_bool _stopping{false};
    /// @brief Locked for as long as run() is running. stop() locks it and never unlocks it.
    static inline std::timed_mutex _running;
    /// @brief Id of the thread that is executing run(), or 0
    static inline std::atomic<pid_t> _thread{0};

  public:
    /**
     * @brief Handle requests until stop() is called.
     *
     * With the backend `none` it returns immediately, because there are no other servers.
     */
    static void run() {
        static const std::array<CComsHandler_t, CAPIO_SERVER_NR_REQUEST> server_request_handlers =
            build_server_request_handlers_table();

        if (typeid(*backend) == typeid(NoneBackend)) {

            CALF_PRINT_COLOR(
                CALF_CLI_LEVEL_INFO,
                "backend is of type NoneBackend. Stopping the listener of the other servers.");
            return;
        }

        START_LOG(gettid(), "call()");
        const std::lock_guard running(_running);
        _thread = gettid();

        while (true) {
            auto request = backend->read_next_request();
            if (_stopping) {
                _thread = 0;
                return; // what the request needs is about to be freed
            }
            const int code = request.get_code();
            if (code < 0 || code >= CAPIO_SERVER_NR_REQUEST ||
                server_request_handlers[code] == nullptr) {
                std::string err_msg =
                    "Ignoring invalid remote request code: " + std::to_string(code);
                CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "%s", err_msg.c_str());
                continue;
            }
            server_request_handlers[code](request);
        }
    }

    /**
     * @brief Make run() return. The server calls this before it frees the backend and the managers
     * that the handlers use.
     * @param timeout Maximum time to wait for the request that is being handled
     * @return true if run() has returned. false if the timeout expired, if the backend cannot be
     * interrupted (MPI), or if the calling thread is the one executing run(), which happens when a
     * handler crashes. In the last two cases it does not wait.
     */
    static bool stop(const std::chrono::milliseconds timeout) {
        _stopping = true;
        if (!backend->interrupt() || _thread == gettid()) {
            return false;
        }
        return _running.try_lock_for(timeout); // never unlocked: the server exits
    }
};

#endif // CAPIO_SERVER_REMOTE_LISTENER_HPP
