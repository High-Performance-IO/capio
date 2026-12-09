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
#include "utils/filesystem.hpp"
#include "utils/server_state.hpp"

long local_rename(const int tid, const std::filesystem::path &oldpath,
                 const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s, newpath=%s)", tid, oldpath.c_str(),
              newpath.c_str());
    if (!storage_manager->tryGet(oldpath)) {
        return 1;
    }
    if (oldpath == newpath) {
        return 0; // it must not be dropped as the file it replaces
    }
    if (const auto replaced = storage_manager->resolve(newpath, false)) {
        replaced->get().dropAsReplaced();
    }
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

long local_leave(const int tid, const std::filesystem::path &oldpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s)", tid, oldpath.c_str());
    if (!storage_manager->tryGet(oldpath)) {
        return 1;
    }
    storage_manager->rename(oldpath, StorageManager::namelessKey());
    if (tid < 0) {
        client_manager->forgetProducedFiles(oldpath);
    } else {
        client_manager->removeProducedFile(tid, oldpath);
    }
    storage_manager->removeFromDirectory(oldpath);
    home_node_service->remove(oldpath);
    return 0;
}

void handle_rename(int tid, const std::filesystem::path &oldpath,
                   const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s, newpath=%s)", tid, oldpath.c_str(),
              newpath.c_str());
    if (const auto c_file = storage_manager->resolve(oldpath)) {
        c_file->get().rename(tid, newpath);
    } else {
        client_manager->replyToClient(tid, 1); // no server holds it
    }
}

void handle_leave(int tid, const std::filesystem::path &oldpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s)", tid, oldpath.c_str());
    handle_rename(tid, oldpath, {});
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
