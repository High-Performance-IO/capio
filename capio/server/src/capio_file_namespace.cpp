#include <atomic>
#include <string>

#include "calf/StlLogger.h"
#include "client-manager/client_manager.hpp"
#include "remote/home_node_service.hpp"
#include "storage/capio_file.hpp"
#include "storage/capio_remote_file.hpp"
#include "storage/manager.hpp"
#include "utils/filesystem.hpp"
#include "utils/server_state.hpp"

// The operations on the name of a file: unlink and rename. Each one is done here if this server
// is the home, and asked to the home otherwise, so that the handlers do not need to know.

namespace {

/// @brief A key no virtual path can name (they all start with "/"), for a file that lost its name
/// but may still be open
std::string nameless_file_key() {
    static std::atomic<unsigned long> count = 0;
    return "left:" + std::to_string(++count);
}

/// @brief Drop the file a rename replaces, if there is one: known here, or only to the table
void drop_replaced(const std::filesystem::path &path) {
    if (const auto c_file = storage_manager->resolve(path, false)) {
        c_file->get().dropAsReplaced();
    }
}

} // namespace

void CapioFile::unlink(const int tid) {
    START_LOG(gettid(), "call(tid=%d, path=%s)", tid, _path.c_str());
    if (const auto home = remoteHome()) {
        CapioRemoteFile(_path, *home).unlink(tid);
        return;
    }
    client_manager->replyToClient(tid, unlinkAsHome());
}

void CapioFile::rename(const int tid, const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s, newpath=%s)", tid, _path.c_str(),
              newpath.c_str());
    if (const auto home = remoteHome()) {
        CapioRemoteFile(_path, *home).rename(tid, newpath);
        return;
    }
    client_manager->replyToClient(tid, newpath.empty() ? leaveAsHome(tid)
                                                       : renameAsHome(tid, newpath));
}

long CapioFile::unlinkAsHome() {
    const std::filesystem::path path = _path; // this is destroyed by the removal
    if (deletable()) {
        storage_manager->remove(path);
        storage_manager->removeFromDirectory(path);
        home_node_service->remove(path);
    }
    return 0;
}

long CapioFile::renameAsHome(const int tid, const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s, newpath=%s)", tid, _path.c_str(),
              newpath.c_str());
    const std::filesystem::path oldpath = _path;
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

long CapioFile::leaveAsHome(const int tid) {
    START_LOG(gettid(), "call(tid=%d, path=%s)", tid, _path.c_str());
    const std::filesystem::path oldpath = _path;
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

void CapioFile::dropAsReplaced() {
    const std::filesystem::path path = _path; // this may be destroyed by the removal
    if (const auto home = remoteHome()) {
        CapioRemoteFile(path, *home).unlink(-1);
        home_node_service->forget(path, *home);
    } else if (home_node_service->getHome(path)) {
        home_node_service->remove(path);
    }
    if (deletable()) {
        storage_manager->remove(path);
    } else {
        storage_manager->rename(path, nameless_file_key());
    }
    storage_manager->removeFromDirectory(path);
}
