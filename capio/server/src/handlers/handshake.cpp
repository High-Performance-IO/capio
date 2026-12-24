#include "handlers.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <unistd.h>
#include <utility>

#include "capiocl/engine.h"
#include "client-manager/client_manager.hpp"
#include "common/requests.hpp"
#include "remote/home_node_service.hpp"
#include "storage/fs_storage_manager.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/fs_root.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"

/// Writable, to start the file system monitor: everything else reads it through
/// CapioCLEngine::get()
extern capiocl::engine::Engine *capio_cl_engine;

bool refuses_variant(const pid_t pid, const char *app_name, const char variant) {
    static char workflow_variant = 0;
    if (variant == 0) {
        return false;
    }
    if (workflow_variant == 0) {
        workflow_variant = variant;
        return false;
    }
    if (variant == workflow_variant) {
        return false;
    }
    const auto library = [](const char kind) {
        return kind == CAPIO_VARIANT_FS ? "libcapio_posix_fs.so" : "libcapio_posix.so";
    };
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                     "Refused process %d (app %s): it uses %s, but this workflow uses %s", pid,
                     app_name, library(variant), library(workflow_variant));
    return true;
}

bool refuses_root(const pid_t pid, const char *app_name, const std::filesystem::path &capio_dir) {
    if (fs_root().known()) {
        if (fs_root().get() == capio_dir) {
            return false;
        }
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                         "Refused process %d (app %s): its CAPIO_DIR is %s, but this server "
                         "streams through %s",
                         pid, app_name, capio_dir.c_str(), fs_root().get().c_str());
        return true;
    }
    if (std::error_code error; !std::filesystem::is_directory(capio_dir, error)) {
        CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                         "Refused process %d (app %s): its CAPIO_DIR %s is not a directory here",
                         pid, app_name, capio_dir.c_str());
        return true;
    }
    fs_root().set(capio_dir);
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING,
                     "No -r given: streaming through %s, the CAPIO_DIR of process %d (app %s)",
                     capio_dir.c_str(), pid, app_name);
    capio_cl_engine->startFileSystemMonitor(capio_dir,
                                            RuntimeConfiguration::get().getMetadataDir(capio_dir));
    return false;
}

/// @brief Read ":<kind>", which follows the variant in a handshake
/// @param text what follows the variant
/// @return the kind, empty if there is none or it is not valid, and how much of @p text it takes
static std::pair<std::string, int> read_kind(const char *const text) {
    if (*text != ':') {
        return {};
    }
    const std::string kind(text + 1, strcspn(text + 1, " "));
    const bool valid = kind.size() <= CAPIO_CLIENT_KIND_MAX_LENGTH &&
                       kind.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
                                              "0123456789._-") == std::string::npos;
    return {valid ? kind : std::string{}, 1 + static_cast<int>(kind.size())};
}

void handshake_named_handler(const char *const str) {
    int tid, pid, wait, consumed = 0;
    char app_name[1024];
    char variant = 0;
    if (sscanf(str, "%d %d %1023s %d %c%n", &tid, &pid, app_name, &wait, &variant, &consumed) !=
        5) {
        return;
    }
    const auto [kind, kind_length]        = read_kind(str + consumed);
    const std::filesystem::path capio_dir = request_text(tid, str, consumed + kind_length);
    const bool wrong_variant              = refuses_variant(pid, app_name, variant);
    const bool wrong_root =
        !wrong_variant && variant == CAPIO_VARIANT_FS && refuses_root(pid, app_name, capio_dir);
    const bool refused = wrong_variant || wrong_root;
    client_manager->registerClient(tid, app_name, wait != 0 && !refused, pid, variant, kind);
    if (wrong_variant) {
        client_manager->replyToClient(tid, CAPIO_REPLY_VARIANT_REFUSED);
    } else if (wrong_root) {
        client_manager->replyToClient(tid, CAPIO_REPLY_ROOT_REFUSED);
    } else if (wait == 0) {
        client_manager->replyToClient(tid, 1);
    }
}
