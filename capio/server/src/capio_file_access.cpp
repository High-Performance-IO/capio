#include "calf/StlLogger.h"
#include "client-manager/client_manager.hpp"
#include "handlers.hpp"
#include "storage/capio_file.hpp"
#include "storage/capio_remote_file.hpp"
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
    // A producer sees the file as it wrote it, even when another server holds it
    if (isCommitted() || !isRemote() || CapioCLEngine::get().isFirable(_path) ||
        client_manager->isProducer(tid, _path)) {
        client_manager->replyToClient(tid, getFileSize());
        client_manager->replyToClient(tid, static_cast<int>(isDirectory() ? 1 : 0));
        return;
    }
    createBuffer(_path, false);
    CapioRemoteFile(_path, *remoteHome()).stat(tid);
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
