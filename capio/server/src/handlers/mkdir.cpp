/**
 * @file mkdir.cpp
 * @brief Implementation of the `CAPIO_REQUEST_MKDIR` client request handler.
 */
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

void mkdir_handler(const char *const str) {
    int tid, consumed = 0;
    unsigned int mode;
    if (sscanf(str, "%d %u%n", &tid, &mode, &consumed) != 2) {
        return;
    }
    const std::string pathname = request_text(tid, str, consumed);
    const off64_t result       = storage_manager->createDirectory(tid, pathname);
    if (result == 0) {
        storage_manager->get(pathname).setAttributes(mode, CAPIO_ATTRIBUTE_UNCHANGED,
                                                     CAPIO_ATTRIBUTE_UNCHANGED);
    }
    client_manager->replyToClient(tid, result);
}
