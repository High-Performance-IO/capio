#include "calf/StlLogger.h"
#include "client-manager/client_manager.hpp"
#include "handlers.hpp"
#include "storage/capio_file.hpp"
#include "storage/capio_remote_file.hpp"
#include "remote/home_node_service.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/filesystem.hpp"
#include "utils/server_state.hpp"

// The operations that answer a client with what the file holds. A producer sees the file it
// wrote, so it is served here; for a file held by another server the copy kept here is used when
// it has the data, and the home is asked otherwise.

void CapioFile::read(const int tid, const int fd, const off64_t count, const bool is_prod) {
    if (!is_prod) {
        if (const auto home = remoteHome()) {
            CapioRemoteFile(_path, *home).read(*this, tid, fd, count);
            return;
        }
    }
    handle_local_read(tid, fd, count, is_prod);
}

void CapioFile::getdents(const int tid, const int fd, const off64_t count, const bool is_prod) {
    if (!is_prod) {
        if (const auto home = remoteHome()) {
            CapioRemoteFile(_path, *home).getdents(*this, tid, fd, count);
            return;
        }
    }
    send_dirent_to_client(tid, fd, *this, storage_manager->getFileOffset(tid, fd), count);
}

void CapioFile::stat(const int tid) {
    const auto home = remoteHome();
    // A producer sees the file as it wrote it, even when another server holds it
    if (!home || isCommitted() || CapioCLEngine::get().isFirable(_path) ||
        client_manager->isProducer(tid, _path)) {
        client_manager->replyToClient(tid, getFileSize());
        client_manager->replyToClient(tid, static_cast<int>(isDirectory() ? 1 : 0));
        return;
    }
    createBuffer(_path, false);
    CapioRemoteFile(_path, *home).stat(tid);
}

void CapioFile::copyFileRange(const CSCopyFileRange_t &copy, const bool is_prod) {
    if (!is_prod) {
        if (const auto home = remoteHome()) {
            CapioRemoteFile(_path, *home).copyFileRange(copy);
            return;
        }
    }
    handle_local_copy_file_range(copy, is_prod);
}

bool CapioFile::claimCreation(const int tid) {
    if (!claimFirstWrite()) {
        return false;
    }
    if (home_node_service->claimHome(_path)) {
        storage_manager->updateDirectory(tid, _path);
    } else {
        create();
    }
    return true;
}

void CapioFile::unlink(const int tid) {
    if (const auto home = remoteHome()) {
        CapioRemoteFile(_path, *home).unlink(tid);
        return;
    }
    unlinkLocal();
    client_manager->replyToClient(tid, 0);
}

void CapioFile::unlinkLocal() {
    if (!deletable()) {
        return;
    }
    const std::filesystem::path path = _path; // the removal destroys this file
    storage_manager->remove(path);
    storage_manager->removeFromDirectory(path);
    home_node_service->remove(path);
}

void CapioFile::rename(const int tid, const std::filesystem::path &newpath) {
    if (const auto home = remoteHome()) {
        CapioRemoteFile(_path, *home).rename(tid, newpath);
        return;
    }
    renameLocal(tid, newpath);
    client_manager->replyToClient(tid, 0);
}

void CapioFile::renameLocal(const int tid, const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s, newpath=%s)", tid, _path.c_str(),
              newpath.c_str());
    const std::filesystem::path oldpath = _path; // the rename changes the path of this file
    if (newpath.empty()) {
        storage_manager->rename(oldpath, StorageManager::namelessKey());
        if (tid < 0) {
            client_manager->forgetProducedFiles(oldpath);
        } else {
            client_manager->removeProducedFile(tid, oldpath);
        }
        storage_manager->removeFromDirectory(oldpath);
        home_node_service->remove(oldpath);
        return;
    }
    if (oldpath == newpath) {
        return; // it must not be dropped as the file it replaces
    }
    if (const auto replaced = storage_manager->resolve(newpath, false)) {
        replaced->get().dropAsReplaced();
    }
    storage_manager->rename(oldpath, newpath);
    // The renaming process produced the file it renames: commit it under its new name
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
}

void CapioFile::renamed(const int tid, const long result, const std::filesystem::path &newpath) {
    const std::filesystem::path oldpath = _path; // the rename changes the path of this file
    if (result == 0 && !newpath.empty()) {
        client_manager->renameProducedFiles(oldpath, newpath);
        if (!storage_manager->tryGet(newpath)) {
            storage_manager->rename(oldpath, newpath);
        }
    }
    client_manager->replyToClient(tid, result);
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
        storage_manager->rename(path, StorageManager::namelessKey());
    }
    storage_manager->removeFromDirectory(path);
}
