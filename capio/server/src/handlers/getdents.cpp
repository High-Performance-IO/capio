#include "handlers.hpp"

#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <unistd.h>

#include "client-manager/client_manager.hpp"
#include "remote/backend.hpp"
#include "remote/home_node_service.hpp"
#include "remote/requests.hpp"
#include "storage/fs_storage_manager.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

void handle_getdents(int tid, int fd, long int count) {
    START_LOG(gettid(), "call(tid=%d, fd=%d, count=%ld)", tid, fd, count);

    const std::string &app_name                = client_manager->getAppName(tid);
    const std::filesystem::path &path_to_check = storage_manager->getPath(tid, fd);
    const bool is_prod = CapioCLEngine::get().isProducer(path_to_check, app_name);

    if (!is_prod && !home_node_service->getHome(path_to_check)) {
        thread_manager().startWaiter(thread_name("getdents", path_to_check, tid, "its creation"),
                                     [tid, fd, count, path_to_check] {
                                         START_LOG(gettid(), "call(tid=%d, fd=%d, count=%ld)", tid,
                                                   fd, count);
                                         home_node_service->waitForHome(path_to_check);
                                         storage_manager->get(path_to_check)
                                             .getdents(tid, fd, count, false);
                                     });
        return;
    }
    storage_manager->get(path_to_check).getdents(tid, fd, count, is_prod);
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
