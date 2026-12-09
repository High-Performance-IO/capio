#include "common/requests.hpp"
#include "handlers.hpp"

#include <cstdio>
#include <filesystem>
#include <string>
#include <unistd.h>

#include "client-manager/client_manager.hpp"
#include "remote/home_node_service.hpp"
#include "storage/fs_storage_manager.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/server_state.hpp"

long local_unlink(const std::filesystem::path &path) {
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

void unlink_handler(const char *const str) {
    int tid, consumed = 0;
    if (sscanf(str, "%d%n", &tid, &consumed) != 1) {
        return;
    }
    const std::string path = request_text(tid, str, consumed);
    if (CapioCLEngine::get().isExcluded(path)) {
        client_manager->replyToClient(tid, CAPIO_REPLY_EXCLUDED);
        return;
    }
    if (const auto c_file = storage_manager->resolve(path)) {
        c_file->get().unlink(tid);
    } else {
        client_manager->replyToClient(tid, -1); // no server holds it
    }
}
