/**
 * @file access.cpp
 * @brief Implementation of the `CAPIO_REQUEST_ACCESS` client request handler.
 */
#include "common/requests.hpp"
#include "handlers.hpp"

#include <cstdio>
#include <filesystem>
#include <string>
#include <unistd.h>

#include "client-manager/manager.hpp"
#include "remote/home_node_service.hpp"
#include "storage/fs_manager.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/server_state.hpp"

void access_handler(const char *const str) {
    START_LOG(gettid(), "call(str=%s)", str);
    int tid, consumed = 0;
    if (sscanf(str, "%d%n", &tid, &consumed) != 1) {
        return;
    }
    const std::string path = request_text(tid, str, consumed);

    if (CapioCLEngine::get().isExcluded(path)) {
        client_manager->replyToClient(tid, CAPIO_REPLY_EXCLUDED);
        return;
    }

    client_manager->replyToClient(tid, home_node_service->getHome(path) ? 0 : -1);
}
