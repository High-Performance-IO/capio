/**
 * @file stat.cpp
 * @brief Implementation of `stat`, `fstat`, `setattr`, and FS `consent` client request handlers.
 */
#include "common/requests.hpp"
#include "handlers.hpp"

#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <pthread.h>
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
#include "utils/fs_root.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"
#include "utils/types.hpp"

void reply_stat(int tid, const std::filesystem::path &path) {
    START_LOG(gettid(), "call(tid=%d, path=%s)", tid, path.c_str());

    if (!home_node_service->getHome(path) && !home_node_service->lookup(path)) {
        LOG("path %s is not present in any node", path.c_str());
        // if it is in configuration file then wait otherwise fail

        if (const std::string &app_name = client_manager->getAppName(tid);
            CapioCLEngine::get().isProducer(path, app_name)) {
            LOG("Metadata do not contains file or globs did not contain file or app is "
                "producer.");
            send_no_stat(tid, -1);
        } else {
            LOG("File found but not ready yet. Starting a thread to wait for file %s",
                path.c_str());
            after_home_is_known(
                "stat", path, tid, "its commit",
                [tid, path] { storage_manager->get(path).stat(tid); },
                [tid] { send_no_stat(tid, -1); }); // released: ENOENT
        }
        return;
    }
    auto c_file_opt   = storage_manager->tryGet(path);
    CapioFile &c_file = c_file_opt ? c_file_opt->get() : storage_manager->addFile(path);
    LOG("Obtained capio file. ready to reply to client");
    c_file.stat(tid);
}

void fstat_handler(const char *const str) {
    int tid, fd;
    sscanf(str, "%d %d", &tid, &fd);

    reply_stat(tid, storage_manager->getPath(tid, fd));
}

void stat_handler(const char *const str) {
    int tid, consumed = 0;
    if (sscanf(str, "%d%n", &tid, &consumed) != 1) {
        return;
    }
    const std::string path = request_text(tid, str, consumed);
    if (CapioCLEngine::get().isExcluded(path)) {
        send_no_stat(tid, CAPIO_REPLY_EXCLUDED);
        return;
    }
    reply_stat(tid, path);
}

void setattr_handler(const char *const str) {
    START_LOG(gettid(), "call(str=%s)", str);
    int tid, fd, consumed = 0;
    unsigned int mode, uid, gid;
    if (sscanf(str, "%d %d %u %u %u%n", &tid, &fd, &mode, &uid, &gid, &consumed) != 5) {
        return;
    }
    const std::string sent = request_text(tid, str, consumed);
    const std::filesystem::path path =
        fd < 0 ? std::filesystem::path(sent) : storage_manager->getPath(tid, fd);
    if (fd < 0 && CapioCLEngine::get().isExcluded(path)) {
        client_manager->replyToClient(tid, CAPIO_REPLY_EXCLUDED);
        return;
    }
    // A file open here exists. A path exists if some server is its home.
    const bool exists = !path.empty() && (fd >= 0 || home_node_service->getHome(path) ||
                                          home_node_service->lookup(path));
    const auto c_file = exists ? storage_manager->resolve(path) : std::nullopt;
    if (!c_file) {
        client_manager->replyToClient(tid, -1);
        return;
    }
    c_file->get().setAttributes(mode, uid, gid);
    client_manager->replyToClient(tid, 0);
}

void consent_handler(const char *const str) {
    int tid, consumed = 0;
    if (sscanf(str, "%d%n", &tid, &consumed) != 1) {
        return;
    }
    const std::filesystem::path path = fs_request_path(tid, str, consumed);

    std::error_code error;
    const bool exists = std::filesystem::exists(fs_root().real(path), error);
    if (!exists && !FsStorageManager::waitsForCreation(tid, path)) {
        client_manager->replyToClient(tid, 0);
        return;
    }
    if (exists) {
        if (CapioCLEngine::get().isExcluded(path) || FsStorageManager::isProducer(tid, path)) {
            client_manager->replyToClient(tid, 1);
            return;
        }
        // Directories are never committed, except those with an on_n_files rule
        if ((std::filesystem::is_directory(fs_root().real(path), error) &&
             CapioCLEngine::get().getCommitRule(path) != capiocl::commitRules::ON_N_FILES) ||
            !FsStorageManager::isDeclared(path)) {
            client_manager->replyToClient(tid, 0);
            return;
        }
        if (CapioCLEngine::get().isFirable(path)) {
            client_manager->replyToClient(tid, 1);
            return;
        }
    }
    const auto consent = std::make_shared<off64_t>(0);
    thread_manager().startReleasable(
        thread_name("stat", path, tid, "its consent"),
        // Released, the kernel answers this call, and the client asks again at the next one
        [tid] { client_manager->replyToClient(tid, 0); },
        [path, consent] { *consent = fs_storage_manager->waitForConsent(path); },
        [tid, consent] { client_manager->replyToClient(tid, *consent); });
}
