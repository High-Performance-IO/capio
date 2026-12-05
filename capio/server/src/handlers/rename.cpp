#include "handlers.hpp"

#include <cstdio>
#include <filesystem>
#include <string>
#include <unistd.h>

#include "client-manager/client_manager.hpp"
#include "remote/handlers/namespace.hpp"
#include "storage/fs_storage_manager.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/server_state.hpp"

void handle_rename(int tid, const std::filesystem::path &oldpath,
                   const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s, newpath=%s)", tid, oldpath.c_str(),
              newpath.c_str());

    if (const auto home = remote_home(oldpath)) {
        request_remote_rename(tid, oldpath, newpath, *home); // its reply answers the client
        return;
    }
    client_manager->replyToClient(tid, rename_local_file(tid, oldpath, newpath));
}

void handle_leave(int tid, const std::filesystem::path &oldpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s)", tid, oldpath.c_str());
    if (const auto home = remote_home(oldpath)) {
        request_remote_rename(tid, oldpath, {}, *home);
        return;
    }
    client_manager->replyToClient(tid, leave_local_file(tid, oldpath));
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
