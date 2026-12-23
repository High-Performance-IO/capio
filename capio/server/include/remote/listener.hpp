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
        LOG("backend selected: tailnet");
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Starting CAPIO with tailnet backend");
        if (configuration.getTailnetControlUrl().empty()) {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                             "The tailnet backend needs capio.backend.config.tailnet.control_url");
            exit(EXIT_FAILURE);
        }
        // Like the node name of the other backends, the name defaults to the host name
        std::array<char, HOST_NAME_MAX + 1> host{};
        gethostname(host.data(), HOST_NAME_MAX);
        const std::string tailnet_hostname = configuration.getTailnetHostname().empty()
                                                 ? tailnet_hostname_from(host.data())
                                                 : configuration.getTailnetHostname();
        try {
            return new TailnetBackend(configuration.getTailnetControlUrl(),
                                      configuration.getTailnetAuthKey(), tailnet_hostname,
                                      configuration.getTailnetStateDir(),
                                      configuration.getTailnetPort());
        } catch (const std::exception &error) {
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Tailnet backend failed: %s", error.what());
            exit(EXIT_FAILURE);
        }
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

/// @brief Reads the requests of the other servers, and gives each one to its handler.
class RemoteListener {
    /// @brief Set when the server stops
    static inline std::atomic_bool _stopping{false};
    /// @brief Held while run() runs, and for good once the server stops
    static inline std::timed_mutex _running;
    /// @brief The thread in run(), 0 if none
    static inline std::atomic<pid_t> _thread{0};

  public:
    /// @brief Handle the requests until stop(). It returns at once with the backend `none`, as no
    /// other server can send anything.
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
     * @brief End run(), before the backend and the managers that it uses are freed.
     * @param timeout How long to wait for the request being handled
     * @return Whether run() ended. It does not with a backend that cannot be interrupted (MPI), nor
     * when it is the calling thread, after a fault in a handler: nothing is waited for then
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
