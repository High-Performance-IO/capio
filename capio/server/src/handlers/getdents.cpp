/**
 * @file getdents.cpp
 * @brief Implementation of the `CAPIO_REQUEST_GETDENTS` and `CAPIO_REQUEST_GETDENTS64` handlers.
 */
#include "handlers.hpp"

#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <unistd.h>

#include "client-manager/manager.hpp"
#include "remote/backend.hpp"
#include "remote/home_node_service.hpp"
#include "remote/requests.hpp"
#include "storage/fs_manager.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

void handle_getdents(int tid, int fd, long int count) {
    START_LOG(gettid(), "call(tid=%d, fd=%d, count=%ld)", tid, fd, count);

    const std::filesystem::path &path_to_check = storage_manager->getPath(tid, fd);
    if (path_to_check.empty()) {
        LOG("The client has no such descriptor");
        client_manager->replyToClient(tid, CAPIO_REPLY_BAD_DESCRIPTOR);
        return;
    }
    const std::string &app_name = client_manager->getAppName(tid);
    const bool is_prod          = CapioCLEngine::get().isProducer(path_to_check, app_name);

    serve_when_file_exists("getdents", path_to_check, tid, is_prod,
                           [path_to_check, tid, fd, count](bool prod) {
                               storage_manager->get(path_to_check).getdents(tid, fd, count, prod);
                           });
}

void getdents_handler(const char *const str) {
    int tid, fd;
    off64_t count, offset = 0;
    sscanf(str, "%d %d %ld %ld", &tid, &fd, &count, &offset);
    const pid_t pid = client_manager->getPid(tid);
    if (fs_storage_manager->ownsDescriptor(pid, fd)) {
        fs_storage_manager->list(tid, pid, fd, offset, count);
        return;
    }
    handle_getdents(tid, fd, count);
}
