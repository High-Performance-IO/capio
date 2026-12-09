#include <algorithm>
#include <chrono>
#include <thread>

#include "calf/StlLogger.h"
#include "common/requests.hpp"
#include "remote/backend.hpp"
#include "remote/home_node_service.hpp"
#include "remote/requests.hpp"
#include "remote/replication.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

namespace {

/// @brief How often the home asks CAPIO-CL whether a file it holds was committed
constexpr std::chrono::milliseconds COMMIT_POLL_INTERVAL{100};

} // namespace

void forward_data(const std::filesystem::path &path, const CapioFile &c_file, off64_t offset,
                  const off64_t end) {
    START_LOG(gettid(), "call(path=%s, offset=%ld, end=%ld)", path.c_str(), offset, end);
    const auto home = home_node_service->getHome(path);
    if (!home || *home == backend->get_node_name()) {
        return;
    }
    if (offset >= end) {
        const std::string message = server_request(CAPIO_SERVER_REQUEST_WRITE, path, offset, 0);
        backend->send_request(message.c_str(), static_cast<int>(message.size()), *home);
        return;
    }
    while (offset < end) {
        const off64_t nbytes = std::min<off64_t>(end - offset, backend->max_file_transfer_size());
        const std::string message =
            server_request(CAPIO_SERVER_REQUEST_WRITE, path, offset, nbytes);
        backend->send_file(message.c_str(), static_cast<int>(message.size()),
                           c_file.getBuffer() + offset, nbytes, *home);
        offset += nbytes;
    }
}

void forward_close(const std::filesystem::path &path) {
    if (const auto home = home_node_service->getHome(path);
        home && *home != backend->get_node_name()) {
        const std::string message = server_request(CAPIO_SERVER_REQUEST_CLOSE, path);
        backend->send_request(message.c_str(), static_cast<int>(message.size()), *home);
    }
}

void watch_commit(const std::filesystem::path &path) {
    thread_manager().startWaiter(
        thread_name("commit", path, backend->get_node_name(), "CAPIO-CL"), [path] {
            // CAPIO-CL tells nothing when a file is committed: it is asked, until the file is
            // committed, removed, or the server stops
            while (!thread_manager().stopped()) {
                const auto c_file = storage_manager->tryGet(path);
                if (!c_file) {
                    return;
                }
                if (c_file->get().isCommitted()) {
                    return; // by its close
                }
                if (CapioCLEngine::get().isCommitted(path)) {
                    c_file->get().setCommitted();
                    c_file->get().dump();
                    return;
                }
                std::this_thread::sleep_for(COMMIT_POLL_INTERVAL);
            }
        });
}

void receive_data(const std::filesystem::path &path, const std::string &source,
                  const off64_t offset, const off64_t nbytes) {
    START_LOG(gettid(), "call(path=%s, source=%s, offset=%ld, nbytes=%ld)", path.c_str(),
              source.c_str(), offset, nbytes);
    const auto existing = storage_manager->tryGet(path);
    CapioFile &c_file   = existing ? existing->get() : storage_manager->addFile(path);
    if (nbytes > 0) {
        c_file.createBuffer(path, true);
        if (offset + nbytes > c_file.getBufSize()) {
            c_file.expandBuffer(offset + nbytes);
        }
        c_file.readFromNode(source, offset, nbytes);
        c_file.insertSector(offset, offset + nbytes);
    }
    if (c_file.claimFirstWrite()) {
        if (home_node_service->claimHome(path)) {
            storage_manager->updateDirectory(-1, path);
        }
        watch_commit(path);
    }
}

void receive_close(const std::filesystem::path &path) {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    const auto existing = storage_manager->tryGet(path);
    if (!existing) {
        LOG("file was removed");
        return;
    }
    CapioFile &c_file = existing->get();
    c_file.open(); // the close of the other server: it leaves the descriptors open here alone
    c_file.close();
    if (CapioCLEngine::get().getCommitRule(path) == capiocl::commitRules::ON_CLOSE &&
        c_file.closed()) {
        c_file.setCommitted();
        c_file.dump();
    }
}
