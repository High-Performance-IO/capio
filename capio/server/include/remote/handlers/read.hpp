#ifndef CAPIO_SERVER_REMOTE_HANDLERS_READ_HPP
#define CAPIO_SERVER_REMOTE_HANDLERS_READ_HPP

#include <algorithm>
#include <utility>

#include "calf/StlLogger.h"
#include "remote/backend.hpp"
#include "remote/remote_replies.hpp"
#include "remote/requests.hpp"
#include "storage/capio_file_guard.hpp"
#include "storage/manager.hpp"
#include "utils/common.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

/**
 * @brief Serve a read using a file kept alive by the caller
 * @param c_file file to read
 * @param dest destination server
 * @param tid client thread
 * @param fd client descriptor
 * @param count requested byte count
 * @param offset requested file offset
 * @param complete whether the file is committed
 * @param is_getdents whether this is a directory listing
 */
inline void serve_remote_read(const CapioFile &c_file, const std::string &dest, int tid, int fd,
                              off64_t count, off64_t offset, bool complete, bool is_getdents) {
    START_LOG(gettid(),
              "call(path=%s, dest=%s, tid=%d, fd=%d, count=%ld, offset=%ld, complete=%s, "
              "is_getdents=%s)",
              c_file.path().c_str(), dest.c_str(), tid, fd, count, offset,
              complete ? "true" : "false", is_getdents ? "true" : "false");

    // The backend cannot send more in one message (MTCL: 4 GiB); without this cap a
    // larger reply threw in send_file and the server died, leaving the reader waiting.
    const long int nbytes =
        std::min<long int>(remote_reply_size(c_file, offset), backend->max_file_transfer_size());
    const off64_t file_size = c_file.getStoredSize();

    c_file.useData(offset, nbytes, [&](char *data) {
        serve_remote_read_request(tid, fd, count, nbytes, file_size, complete, is_getdents, dest,
                                  data);
    });
}

/**
 * @brief Resolve a path and serve a remote read
 * @param path virtual path of the file
 * @param dest destination server
 * @param tid client thread
 * @param fd client descriptor
 * @param count requested byte count
 * @param offset requested file offset
 * @param complete whether the file is committed
 * @param is_getdents whether this is a directory listing
 */
inline void serve_remote_read(const std::filesystem::path &path, const std::string &dest, int tid,
                              int fd, off64_t count, off64_t offset, bool complete,
                              bool is_getdents) {
    serve_remote_read(storage_manager->get(path), dest, tid, fd, count, offset, complete,
                      is_getdents);
}

inline void handle_read_reply(int tid, int fd, long count, off64_t file_size, off64_t nbytes,
                              bool complete, bool is_getdents) {
    START_LOG(
        gettid(),
        "call(tid=%d, fd=%d, count=%ld, file_size=%ld, nbytes=%ld, complete=%s, is_getdents=%s)",
        tid, fd, count, file_size, nbytes, complete ? "true" : "false",
        is_getdents ? "true" : "false");

    const std::filesystem::path &path = storage_manager->getPath(tid, fd);
    CapioFile &c_file                 = storage_manager->get(path);
    off64_t offset                    = storage_manager->getFileOffset(tid, fd);
    c_file.setRealFileSize(file_size);
    c_file.setCommitted(complete);

    off64_t end_of_sector = c_file.getSectorEnd(offset);
    c_file.createBuffer(path, false);
    off64_t bytes_read;
    off64_t end_of_read = offset + count;
    if (end_of_sector > end_of_read) {
        end_of_sector = end_of_read;
        bytes_read    = count;
    } else {
        bytes_read = end_of_sector - offset;
    }
    if (is_getdents) {
        send_dirent_to_client(tid, fd, c_file, offset, bytes_read);
    } else {
        // The offset is set before the reply: this runs on the remote listener thread, so once
        // the client has its answer it may close fd before the offset is stored.
        storage_manager->setFileOffset(tid, fd, offset + bytes_read);
        c_file.useData(offset, bytes_read, [&](char *data) {
            client_manager->replyToClientWithData(tid, offset + bytes_read, data, bytes_read);
        });
    }
}

/// @brief Wait with a guard, then serve a read by path
/// @param path virtual path of the file
/// @param dest destination server
/// @param tid client thread
/// @param fd client descriptor
/// @param count requested byte count
/// @param offset requested file offset
/// @param wanted bytes needed from a streaming read
/// @param is_getdents whether this is a directory listing
/// @param streams whether to wait for data instead of commit
/// @param guarded_file guard that keeps the file alive during the wait
inline void wait_for_data(const std::filesystem::path &path, const std::string &dest, int tid,
                          int fd, off64_t count, off64_t offset, off64_t wanted, bool is_getdents,
                          bool streams, CapioFileGuard &guarded_file) {
    START_LOG(gettid(),
              "call(path=%s, dest=%s, tid=%d, fs=%d, count=%ld, offset=%ld, is_getdents=%s)",
              path.c_str(), dest.c_str(), tid, fd, count, offset, is_getdents ? "true" : "false");

    // wait that the wanted bytes are written, or the whole file if the reader must not see it
    // before
    if (streams) {
        guarded_file.waitForData(offset + wanted);
    } else {
        guarded_file.waitForCommit();
    }
    guarded_file.reset();
    if (thread_manager().stopped()) {
        return;
    }
    const auto file = storage_manager->tryGet(path);
    if (!file) {
        serve_remote_read_request(tid, fd, count, 0, 0, true, is_getdents, dest, nullptr);
        return;
    }
    serve_remote_read(file->get(), dest, tid, fd, count, offset, file->get().isCommitted(),
                      is_getdents);
}

/**
 * @brief Blocking compatibility wrapper for wait_for_data()
 * @param path virtual path of the file
 * @param dest destination server
 * @param tid client thread
 * @param fd client descriptor
 * @param count requested byte count
 * @param offset requested file offset
 * @param wanted bytes needed from a streaming read
 * @param is_getdents whether this is a directory listing
 * @param streams whether to wait for data instead of commit
 */
inline void wait_for_data(const std::filesystem::path &path, const std::string &dest, int tid,
                          int fd, off64_t count, off64_t offset, off64_t wanted, bool is_getdents,
                          bool streams) {
    auto guarded_file = storage_manager->createFileGuard(path);
    if (!guarded_file) {
        serve_remote_read_request(tid, fd, count, 0, 0, true, is_getdents, dest, nullptr);
        return;
    }
    wait_for_data(path, dest, tid, fd, count, offset, wanted, is_getdents, streams, *guarded_file);
}

/**
 * @brief Serve a read of another server, at once or when the file allows it
 * @param path virtual path of the file
 * @param source source server
 * @param tid client thread
 * @param fd client descriptor
 * @param count requested byte count
 * @param offset requested file offset
 * @param flags remote read flags
 *
 * A file that is not firable is held until its commit, except from its producers and from
 * directory listings.
 */
inline void handle_remote_read(const std::filesystem::path &path, const std::string &source,
                               int tid, int fd, off64_t count, off64_t offset, int flags) {
    const bool is_getdents = flags & REMOTE_READ_GETDENTS;
    START_LOG(gettid(),
              "call(path=%s, source=%s, tid=%d, fd=%d, count=%ld, offset=%ld, is_getdents=%s)",
              path.c_str(), source.c_str(), tid, fd, count, offset, is_getdents ? "true" : "false");

    CapioFile &c_file  = storage_manager->get(path);
    const bool firable = CapioCLEngine::get().isFirable(path);
    // A listing of a firable directory returns the entries that are there, and waits only for the
    // next one: the buffer of the client is larger than most directories
    const off64_t wanted =
        is_getdents && firable ? static_cast<off64_t>(sizeof(linux_dirent64)) : count;
    const bool data_available = offset + wanted <= c_file.getStoredSize();
    if (c_file.isCommitted() || (firable && data_available)) {
        serve_remote_read(c_file, source, tid, fd, count, offset, c_file.isCommitted(),
                          is_getdents);
    } else {
        const bool streams = firable || is_getdents || (flags & REMOTE_READ_BY_PRODUCER);
        auto guarded_file  = storage_manager->createFileGuard(path);
        if (!guarded_file) {
            serve_remote_read_request(tid, fd, count, 0, 0, true, is_getdents, source, nullptr);
            return;
        }
        thread_manager().startWaiter(thread_name("read", path, source, "its data"),
                                     [path, guarded_file = std::move(*guarded_file), source, tid,
                                      fd, count, offset, wanted, is_getdents, streams]() mutable {
                                         wait_for_data(path, source, tid, fd, count, offset, wanted,
                                                       is_getdents, streams, guarded_file);
                                     });
    }
}

inline void handle_remote_read_reply(const std::string &source, int tid, int fd, off64_t count,
                                     off64_t nbytes, off64_t file_size, bool complete,
                                     bool is_getdents) {
    START_LOG(gettid(),
              "call(source=%s, tid=%d, fd=%d, count=%ld, nbytes=%ld, file_size=%ld, complete=%s, "
              "is_getdents=%s)",
              source.c_str(), tid, fd, count, nbytes, file_size, complete ? "true" : "false",
              is_getdents ? "true" : "false");

    const std::filesystem::path &path = storage_manager->getPath(tid, fd);
    off64_t offset                    = storage_manager->getFileOffset(tid, fd);
    CapioFile &c_file                 = storage_manager->get(path);

    c_file.createBuffer(path, false);
    c_file.setRealFileSize(file_size);
    c_file.read(source, offset, nbytes);
    handle_read_reply(tid, fd, count, file_size, nbytes, complete, is_getdents);
}

/// "<id> <fd> <count> <offset> <REMOTE_READ_* flags> <path>", where the id is for the reply
inline void remote_read_handler(const RemoteRequest &request) {
    int tid, fd, flags, path_start = 0;
    off64_t count, offset;
    if (sscanf(request.get_content(), "%d %d %ld %ld %d %n", &tid, &fd, &count, &offset, &flags,
               &path_start) < 5 ||
        path_start == 0) {
        return;
    }
    handle_remote_read(request.get_content() + path_start, request.get_source(), tid, fd, count,
                       offset, flags);
}

/// "<id> <fd> <count> <bytes sent> <file size> <complete> <is getdents>", and the bytes
inline void remote_read_reply_handler(const RemoteRequest &request) {
    const std::string &dest = request.get_source();
    off64_t count, nbytes, file_size;
    int id, fd, complete, is_getdents;
    sscanf(request.get_content(), "%d %d %ld %ld %ld %d %d", &id, &fd, &count, &nbytes, &file_size,
           &complete, &is_getdents);
    const auto tid = remote_replies->arrived(id);
    if (!tid) {
        discard_file(dest, nbytes);
        return;
    }
    handle_remote_read_reply(dest, *tid, fd, count, nbytes, file_size, complete, is_getdents);
}

#endif // CAPIO_SERVER_REMOTE_HANDLERS_READ_HPP
