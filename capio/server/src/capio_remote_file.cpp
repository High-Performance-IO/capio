/**
 * @file capio_remote_file.cpp
 * @brief Implementation of CapioRemoteFile home-node request forwarding.
 */

#include <algorithm>

#include "calf/StlLogger.h"
#include "common/requests.hpp"
#include "handlers.hpp"
#include "remote/backend.hpp"
#include "remote/handlers/copy_file_range.hpp"
#include "remote/remote_replies.hpp"
#include "remote/requests.hpp"
#include "storage/file/file.hpp"
#include "storage/file/remote.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/server_state.hpp"

CapioRemoteFile::CapioRemoteFile(const std::filesystem::path &path, std::string home)
    : _path(path), _home(std::move(home)) {}

void CapioRemoteFile::forwardData(const CapioFile &file, off64_t offset, const off64_t end) const {
    START_LOG(gettid(), "call(path=%s, offset=%ld, end=%ld)", _path.c_str(), offset, end);
    while (offset < end) {
        const off64_t nbytes = std::min<off64_t>(end - offset, backend->max_file_transfer_size());
        const std::string message =
            server_request(CAPIO_SERVER_REQUEST_WRITE, _path, offset, nbytes);
        file.useData(offset, nbytes, [&](char *data) {
            backend->send_file(message.c_str(), static_cast<int>(message.size()), data, nbytes,
                               _home);
        });
        offset += nbytes;
    }
}

void CapioRemoteFile::create() const {
    const std::string message = server_request(CAPIO_SERVER_REQUEST_CREATE, _path);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), _home);
}

void CapioRemoteFile::close() const {
    const std::string message = server_request(CAPIO_SERVER_REQUEST_CLOSE, _path);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), _home);
}

void CapioRemoteFile::unlink(const int tid) const {
    START_LOG(gettid(), "call(tid=%d, path=%s)", tid, _path.c_str());
    int id = -1; // no reply is needed
    if (tid >= 0) {
        const auto expected =
            remote_replies->expect(tid, _home, RemoteReplies::ReplyFormat::NUMBER);
        if (!expected) {
            return;
        }
        id = *expected;
    }
    const std::string message = server_request(CAPIO_SERVER_REQUEST_UNLINK, _path, id);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), _home);
}

void CapioRemoteFile::truncate(const int tid) const {
    START_LOG(gettid(), "call(tid=%d, path=%s)", tid, _path.c_str());
    const auto id = remote_replies->expect(tid, _home, RemoteReplies::ReplyFormat::NUMBER);
    if (!id) {
        return;
    }
    const std::string message = server_request(CAPIO_SERVER_REQUEST_TRUNCATE, _path, *id);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), _home);
}

void CapioRemoteFile::rename(const int tid, const std::filesystem::path &newpath) const {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s, newpath=%s)", tid, _path.c_str(),
              newpath.c_str());
    const auto id = remote_replies->expect(tid, _home, RemoteReplies::ReplyFormat::NUMBER);
    if (!id) {
        return;
    }
    // The two names are written one after the other, so that either may hold spaces
    const std::string message = server_request(
        CAPIO_SERVER_REQUEST_RENAME, _path.native() + newpath.native(), *id, _path.native().size());
    backend->send_request(message.c_str(), static_cast<int>(message.size()), _home);
}

void CapioRemoteFile::setAttributes(const mode_t mode, const uid_t uid, const gid_t gid) const {
    const std::string message = server_request(CAPIO_SERVER_REQUEST_SETATTR, _path, mode, uid, gid);
    backend->send_request(message.c_str(), static_cast<int>(message.size()), _home);
}

void CapioRemoteFile::publishCommit() const { CapioCLEngine::get().setCommitted(_path); }

void CapioRemoteFile::serve(CapioFile &file, const int tid, const int fd,
                            const off64_t count) const {
    START_LOG(gettid(), "call(tid=%d, fd=%d, count=%ld, home=%s)", tid, fd, count, _home.c_str());
    const off64_t offset        = storage_manager->getFileOffset(tid, fd);
    const off64_t end_of_read   = offset + count;
    const off64_t end_of_sector = file.getSectorEnd(offset);

    if (file.isCommitted() &&
        (end_of_read <= end_of_sector ||
         (end_of_sector == CAPIO_SECTOR_NOT_FOUND ? 0 : end_of_sector) == file.getRealFileSize())) {
        LOG("Handling local read");
        handle_local_read(tid, fd, count, true);
    } else if (end_of_read <= end_of_sector) {
        LOG("Data is present locally and can be served to client");
        file.createBuffer(_path, false);
        file.useData(offset, count, [&](char *data) {
            client_manager->replyToClientWithData(tid, offset + count, data, count);
        });
        storage_manager->setFileOffset(tid, fd, offset + count);
    } else {
        LOG("Delegating to backend remote read");
        handle_remote_read_request(tid, fd, count, false, _home);
    }
}

void CapioRemoteFile::getdents(CapioFile &file, const int tid, const int fd,
                               const off64_t count) const {
    START_LOG(gettid(), "call(tid=%d, fd=%d, count=%ld, home=%s)", tid, fd, count, _home.c_str());
    const off64_t offset        = storage_manager->getFileOffset(tid, fd);
    const off64_t end_of_read   = offset + count;
    const off64_t end_of_sector = file.getSectorEnd(offset);

    if (file.isCommitted() &&
        (end_of_read <= end_of_sector ||
         (end_of_sector == CAPIO_SECTOR_NOT_FOUND ? 0 : end_of_sector) == file.getRealFileSize())) {
        LOG("Handling local read");
        send_dirent_to_client(tid, fd, file, offset, count);
    } else if (end_of_read <= end_of_sector) {
        file.createBuffer(_path, false);
        file.useData(offset, count, [&](char *data) {
            client_manager->replyToClientWithData(tid, offset + count, data, count);
        });
        storage_manager->setFileOffset(tid, fd, offset + count);
    } else {
        LOG("Delegating to backend remote read");
        handle_remote_read_request(tid, fd, count, true, _home);
    }
}

void CapioRemoteFile::stat(const int tid) const { handle_remote_stat_request(tid, _path, _home); }

void CapioRemoteFile::copyFileRange(const CSCopyFileRange_t &copy) const {
    handle_remote_copy_file_range(copy, _home);
}
