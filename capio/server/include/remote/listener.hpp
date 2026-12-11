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

#include <cstdlib>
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

inline Backend *select_backend(int argc, char *argv[]) {
    const auto &configuration = RuntimeConfiguration::get();
    const auto &backend_name  = configuration.getBackendName();
    START_LOG(gettid(), "call(backend_name=%s)", backend_name.c_str());

    if (backend_name.empty() || backend_name == "none") {
        LOG("backend selected: none");
        CALF_PRINT_COLOR(
            CALF_CLI_LEVEL_INFO,
            "Starting CAPIO with default backend (none) as no preferred backend was chosen");
        return new NoneBackend(argc, argv);
    }

    if (backend_name == "mpi") {
#ifdef CAPIO_HAS_MPI
        LOG("backend selected: mpi");
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Starting CAPIO with MPI backend");
        return new MPIBackend(argc, argv);
#else
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                         "MPI backend requested, but MPI support is not compiled in");
        exit(EXIT_FAILURE);
#endif
    }

    if (backend_name == "mtcl") {
        LOG("backend selected: MTCL");
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "Starting CAPIO with MTCL backend");
        return new MTCLBackend(configuration.getMtclProtocol(),
                               std::to_string(configuration.getMtclPort()),
                               configuration.getMtclPollInterval());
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
        return new MPISYNCBackend(argc, argv);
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
    return new NoneBackend(argc, argv);
}

inline void capio_remote_listener() {
    static const std::array<CComsHandler_t, CAPIO_SERVER_NR_REQUEST> server_request_handlers =
        build_server_request_handlers_table();

    if (typeid(*backend) == typeid(NoneBackend)) {

        CALF_PRINT_COLOR(
            CALF_CLI_LEVEL_INFO,
            "backend is of type NoneBackend. Stopping capio_remote_listener() execution.");
        return;
    }

    START_LOG(gettid(), "call()");

    while (true) {
        auto request   = backend->read_next_request();
        const int code = request.get_code();
        if (code < 0 || code >= CAPIO_SERVER_NR_REQUEST ||
            server_request_handlers[code] == nullptr) {
            std::string err_msg = "Ignoring invalid remote request code: " + std::to_string(code);
            CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "%s", err_msg.c_str());
            continue;
        }
        server_request_handlers[code](request);
    }
}

#endif // CAPIO_SERVER_REMOTE_LISTENER_HPP
