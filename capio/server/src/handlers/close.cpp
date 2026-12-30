/**
 * @file close.cpp
 * @brief Implementation of the `CAPIO_REQUEST_CLOSE` client request handler and memory-mode close
 * helper.
 */
#include "handlers.hpp"

#include <cstdio>
#include <filesystem>
#include <string>
#include <unistd.h>

#include "client-manager/manager.hpp"
#include "common/requests.hpp"
#include "remote/home_node_service.hpp"
#include "remote/requests.hpp"
#include "storage/fs_manager.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/server_state.hpp"

void handle_close(int tid, int fd) {
    START_LOG(gettid(), "call(tid=%d, fd=%d)", tid, fd);

    const std::filesystem::path path = storage_manager->getPath(tid, fd);
    if (path.empty()) { // avoid to try to close a file that does not exists
        // (example: try to close() on a dir
        LOG("Path is empty. might be a directory. returning");
        return;
    }

    CapioFile &c_file = storage_manager->get(tid, fd);
    c_file.close();
    LOG("File was closed", path.c_str());

    // The home of a file produced here and held elsewhere counts the close, and keeps the file
    if (!c_file.isDirectory() && client_manager->isProducer(tid, path)) {
        c_file.forwardClose();
    }

    // The close of a directory says nothing about its entries: any client that lists it closes it.
    // An on_close directory is committed by the exit of its producer.
    if (!c_file.isDirectory() &&
        CapioCLEngine::get().getCommitRule(path) == capiocl::commitRules::ON_CLOSE &&
        c_file.closed()) {
        LOG("Capio File %s is closed and commit rule is on_close. setting it to complete",
            path.c_str());
        c_file.commitOnClose();
    }

    LOG("Deleting capio file %s from tid=%d", path.c_str(), tid);
    storage_manager->removeFromTid(tid, fd);
}

void close_handler(const char *str) {
    int tid, fd, error = 0;
    sscanf(str, "%d %d %d", &tid, &fd, &error);
    if (const pid_t pid = client_manager->getPid(tid);
        fs_storage_manager->ownsDescriptor(pid, fd)) {
        fs_storage_manager->closed(tid, pid, fd, error); // a close that failed lost data
    } else {
        handle_close(tid, fd);
    }
}
