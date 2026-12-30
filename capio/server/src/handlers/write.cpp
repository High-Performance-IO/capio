/**
 * @file write.cpp
 * @brief Implementation of the `CAPIO_REQUEST_WRITE` client request handler.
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

void write_handler(const char *const str) {
    std::string request;
    int tid, fd;
    off64_t count;
    sscanf(str, "%d %d %ld", &tid, &fd, &count);

    START_LOG(gettid(), "call(tid=%d, fd=%d, count=%ld)", tid, fd, count);
    // check if another process is waiting for this data
    off64_t offset                    = storage_manager->getFileOffset(tid, fd);
    off64_t end_of_write              = offset + count;
    const std::filesystem::path &path = storage_manager->getPath(tid, fd);
    CapioFile &c_file                 = storage_manager->get(path);
    SPSCQueue &data_buf               = client_manager->getClientToServerDataBuffers(tid);

    c_file.createBuffer(path, !c_file.remoteHome());
    c_file.read(data_buf, offset, count);

    register_written_data(tid, path, c_file, offset, end_of_write);
    storage_manager->setFileOffset(tid, fd, end_of_write);
}
