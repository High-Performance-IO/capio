#include "calf/StlLogger.h"
#include "client-manager/client_manager.hpp"
#include "handlers.hpp"
#include "storage/capio_file.hpp"
#include "storage/capio_remote_file.hpp"
#include "remote/home_node_service.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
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
    const std::filesystem::path path = _path; // the rename changes the path of this file
    client_manager->replyToClient(tid, newpath.empty() ? local_leave(tid, path)
                                                       : local_rename(tid, path, newpath));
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
