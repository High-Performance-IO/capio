/**
 * @file listener.hpp
 * @brief Backend selection (`select_backend()`), remote request handler table, and
 * `RemoteListener` dispatch loop.
 *
 * `RemoteListener::run()` reads server-to-server requests sequentially from `Backend` and
 * dispatches them through the hand-written table built by
 * `build_server_request_handlers_table()`. Unlike client requests, unknown remote request codes
 * are logged and ignored rather than terminating the server. Blocking home-node lookups and long
 * waits must never block this thread; handlers spawn `ThreadManager` waiters when they must wait
 * for data or commit. On shutdown, `RemoteListener::stop()` runs before managers and the backend
 * are freed.
 */
#ifndef CAPIO_SERVER_REMOTE_LISTENER_HPP
#define CAPIO_SERVER_REMOTE_LISTENER_HPP

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "common/constants.hpp"
#include "remote/backend.hpp"
#include "remote/backend/include.hpp"
#include "remote/handlers/control.hpp"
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

/// @brief Function pointer signature for server-to-server request handlers.
typedef void (*CComsHandler_t)(const RemoteRequest &);

/**
 * @brief Build the static dispatch table mapping `CAPIO_SERVER_REQUEST_*` codes to handlers.
 *
 * Populated explicitly by hand (no preprocessor lists or X-macros).
 *
 * @return Compile-time array of handler function pointers indexed by request code.
 */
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
    _server_request_handlers[CAPIO_SERVER_REQUEST_CONTROL]        = remote_control_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_CONTROL_REPLY]  = remote_control_reply_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_TRUNCATE]       = remote_truncate_handler;
    _server_request_handlers[CAPIO_SERVER_REQUEST_TRUNCATE_REPLY] = remote_truncate_reply_handler;

    return _server_request_handlers;
}

/**
 * @brief Instantiate the `Backend` selected by `RuntimeConfiguration::get()` and assign it to the
 * global `backend`.
 *
 * Supports `none` (default), `mtcl`, optional `mpi` / `mpisync` (when built with
 * `CAPIO_HAS_MPI`), and optional `tailnet` (when built with `CAPIO_HAS_TAILNET`). Exits the
 * process if an MPI backend is requested without MPI support; falls back to `NoneBackend` for an
 * unrecognized backend name.
 *
 * @param argc Command-line argument count forwarded to backends that need it (such as MPI).
 * @param argv Command-line argument vector forwarded to backends that need it.
 */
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
        TailnetBackend::make(configuration);
        return;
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

/**
 * @brief Single-threaded receiver loop dispatching incoming server-to-server requests.
 *
 * Reads requests sequentially from `Backend::read_next_request()` and invokes the corresponding
 * handler from `build_server_request_handlers_table()`. Handlers run synchronously on this thread
 * and must return promptly (offloading blocking waits to `ThreadManager` workers and never
 * performing blocking `HomeNodeService` lookups here). Invalid request codes are logged and
 * ignored.
 */
class RemoteListener {
    /// @brief Flag set by `stop()` so `run()` exits as soon as `read_next_request()` returns.
    static inline std::atomic_bool _stopping{false};
    /// @brief Held by `run()` for its entire lifetime; acquired permanently by `stop()` on exit.
    static inline std::timed_mutex _running;
    /// @brief Thread ID of the thread executing `run()`, or `0` when not running.
    static inline std::atomic<pid_t> _thread{0};

  public:
    /**
     * @brief Receive and dispatch remote server requests until `stop()` interrupts the backend.
     *
     * Returns immediately when the active backend is `NoneBackend`, as no peers exist.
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
     * @brief Stop `run()` cleanly before server teardown frees the backend and managers.
     * @param timeout Maximum duration to wait for any in-flight handler to finish.
     * @return `true` if `run()` exited within @p timeout; `false` if @p timeout expired, if the
     * backend cannot be interrupted (for example MPI), or if called from the listener thread
     * itself (e.g., during a crash handler). In the last two cases it returns without waiting.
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
