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

std::optional<std::string> remote_home(const std::filesystem::path &path) {
    auto home = home_node_service->getHome(path);
    if (!home && !storage_manager->tryGet(path)) {
        home = home_node_service->lookup(path);
    }
    if (home && *home != backend->get_node_name()) {
        return home;
    }
    return {};
}

long unlink_here(const std::filesystem::path &path) {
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
    if (const auto home = remote_home(path)) {
        const std::string message = server_request(CAPIO_SERVER_REQUEST_UNLINK, path, tid);
        backend->send_request(message.c_str(), static_cast<int>(message.size()), *home);
        return;
    }
    client_manager->replyToClient(tid, unlink_here(path));
}
