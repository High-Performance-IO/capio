#include "handlers.hpp"

#include <atomic>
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
#include "utils/filesystem.hpp"
#include "utils/server_state.hpp"

long rename_here(const int tid, const std::filesystem::path &oldpath,
                 const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s, newpath=%s)", tid, oldpath.c_str(),
              newpath.c_str());
    if (!storage_manager->tryGet(oldpath)) {
        return 1;
    }
    if (oldpath == newpath) {
        return 0; // it must not be dropped as the file it replaces
    }
    drop_replaced(newpath);
    storage_manager->rename(oldpath, newpath);
    // The renaming process produced the file it renames: commit it under its new name. tid is -1
    // if another server asked.
    if (tid < 0) {
        client_manager->renameProducedFiles(oldpath, newpath);
    } else if (const auto &produced = client_manager->getProducedFiles(tid);
               produced.find(oldpath) != produced.end()) {
        client_manager->removeProducedFile(tid, oldpath);
        client_manager->registerProducedFile(tid, newpath);
    }
    // Drop the old name from its directory: updateDirectory appends newpath's entry without
    // checking for one already there.
    storage_manager->removeFromDirectory(oldpath);
    if (storage_manager->tryGet(get_parent_dir_path(newpath))) {
        storage_manager->updateDirectory(tid, newpath);
    }
    home_node_service->rename(oldpath, newpath);
    return 0;
}

long leave_here(const int tid, const std::filesystem::path &oldpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s)", tid, oldpath.c_str());
    if (!storage_manager->tryGet(oldpath)) {
        return 1;
    }
    storage_manager->rename(oldpath, nameless_file_key());
    if (tid < 0) {
        client_manager->forgetProducedFiles(oldpath);
    } else {
        client_manager->removeProducedFile(tid, oldpath);
    }
    storage_manager->removeFromDirectory(oldpath);
    home_node_service->remove(oldpath);
    return 0;
}

namespace {

/// @brief Ask @p home, the server that holds the file, to rename it: its reply answers the client
void ask_home_to_rename(const std::string &home, const int tid, const std::filesystem::path &oldpath,
                        const std::filesystem::path &newpath) {
    const std::string message = server_request(CAPIO_SERVER_REQUEST_RENAME,
                                               oldpath.native() + newpath.native(), tid,
                                               oldpath.native().size());
    backend->send_request(message.c_str(), static_cast<int>(message.size()), home);
}

} // namespace

void handle_rename(int tid, const std::filesystem::path &oldpath,
                   const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s, newpath=%s)", tid, oldpath.c_str(),
              newpath.c_str());
    if (const auto home = remote_home(oldpath)) {
        ask_home_to_rename(*home, tid, oldpath, newpath);
        return;
    }
    client_manager->replyToClient(tid, rename_here(tid, oldpath, newpath));
}

void handle_leave(int tid, const std::filesystem::path &oldpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s)", tid, oldpath.c_str());
    if (const auto home = remote_home(oldpath)) {
        ask_home_to_rename(*home, tid, oldpath, {});
        return;
    }
    client_manager->replyToClient(tid, leave_here(tid, oldpath));
}

std::string nameless_file_key() {
    static std::atomic<unsigned long> count = 0;
    return "left:" + std::to_string(++count);
}

void drop_replaced(const std::filesystem::path &path) {
    const auto home = home_node_service->getHome(path);
    if (home && *home != backend->get_node_name()) {
        const std::string message = server_request(CAPIO_SERVER_REQUEST_UNLINK, path, -1);
        backend->send_request(message.c_str(), static_cast<int>(message.size()), *home);
        home_node_service->forget(path, *home);
    } else if (home) {
        home_node_service->remove(path);
    }
    if (const auto c_file = storage_manager->tryGet(path)) {
        if (c_file->get().deletable()) {
            storage_manager->remove(path);
        } else {
            storage_manager->rename(path, nameless_file_key());
        }
    }
    storage_manager->removeFromDirectory(path);
}

void complete_rename(const int tid, const long result, const std::filesystem::path &oldpath,
                     const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(tid=%d, result=%ld, oldpath=%s, newpath=%s)", tid, result,
              oldpath.c_str(), newpath.c_str());
    if (result == 0 && !newpath.empty()) {
        client_manager->renameProducedFiles(oldpath, newpath);
        // Descriptors open here on the old name follow the file
        if (storage_manager->tryGet(oldpath) && !storage_manager->tryGet(newpath)) {
            storage_manager->rename(oldpath, newpath);
        }
    }
    client_manager->replyToClient(tid, result);
}

void rename_handler(const char *const str) {
    int tid, consumed = 0;
    size_t old_size;
    if (sscanf(str, "%d %zu%n", &tid, &old_size, &consumed) != 2) {
        return;
    }
    const std::string names = request_text(tid, str, consumed);
    if (names.size() < old_size) {
        return; // the request was truncated
    }
    if (names.size() == old_size) {
        handle_leave(tid, names);
        return;
    }
    handle_rename(tid, names.substr(0, old_size), names.substr(old_size));
}

void rename_fs_handler(const char *const str) {
    int tid, old_in, new_in, consumed = 0;
    size_t old_size;
    if (sscanf(str, "%d %d %d %zu%n", &tid, &old_in, &new_in, &old_size, &consumed) != 4) {
        return;
    }
    const std::string text = request_text(tid, str, consumed);
    const std::string_view names(text);
    START_LOG(gettid(), "call(tid=%d, names=%s)", tid, text.c_str());
    if (names.size() < old_size) {
        LOG("The names are cut: the request was too long");
        return;
    }
    fs_storage_manager->rename(tid, fs_normal_path(names.substr(0, old_size)), old_in != 0,
                               fs_normal_path(names.substr(old_size)), new_in != 0);
}
