/**
 * @file copy_file_range.hpp
 * @brief Server-to-server handlers for `copy_file_range` when the input file lives on a remote
 * home node.
 *
 * When a local client invokes `copy_file_range` on an input file whose home is another server,
 * the client's server serves from its local cached copy if the requested range is already present;
 * otherwise it sends `CAPIO_SERVER_REQUEST_COPY_FILE_RANGE` to the home node. The request carries
 * the descriptors and offsets and echoes them back in `CAPIO_SERVER_REQUEST_COPY_FILE_RANGE_REPLY`
 * along with the input bytes; `RemoteReplies` correlates the reply ID back to the blocked client
 * thread.
 */
#ifndef CAPIO_SERVER_REMOTE_HANDLERS_COPY_FILE_RANGE_HPP
#define CAPIO_SERVER_REMOTE_HANDLERS_COPY_FILE_RANGE_HPP

#include <thread>
#include <utility>

#include "calf/StlLogger.h"
#include "remote/backend.hpp"
#include "remote/remote_replies.hpp"
#include "remote/requests.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"
#include "utils/types.hpp"

/**
 * @brief Serve a client `copy_file_range` whose input file's home node is @p home.
 *
 * Copies immediately from the local replica if the requested sector (or full committed file) is
 * already cached on this server; otherwise sends `CAPIO_SERVER_REQUEST_COPY_FILE_RANGE` to
 * @p home so `handle_remote_copy_file_range_reply()` completes the copy when the bytes arrive.
 *
 * @param copy Copy descriptors, offsets, byte count, and resolved virtual paths.
 * @param home Node name of the input file's home server.
 */
inline void handle_remote_copy_file_range(const CSCopyFileRange_t &copy, const std::string &home) {
    START_LOG(gettid(), "call(tid=%d, path_in=%s, offset_in=%ld, count=%ld)", copy.tid,
              copy.path_in.c_str(), copy.offset_in, copy.count);

    const CapioFile &c_file_in  = storage_manager->get(copy.path_in);
    const off64_t end_of_sector = c_file_in.getSectorEnd(copy.offset_in);
    const bool sector_found     = end_of_sector != CAPIO_SECTOR_NOT_FOUND;
    const bool range_here       = sector_found && copy.offset_in + copy.count <= end_of_sector;
    const bool all_data_here    = c_file_in.isCommitted() &&
                                  (sector_found ? end_of_sector : 0) == c_file_in.getRealFileSize();

    if (range_here || all_data_here) {
        LOG("The data of the input is already on this node");
        copy_file_range_data(copy);
        return;
    }
    handle_remote_copy_file_range_request(copy.tid, copy.fd_in, copy.fd_out, copy.path_in,
                                          copy.offset_in, copy.offset_out, copy.count, home);
}

/**
 * @brief Serve or defer a `CAPIO_SERVER_REQUEST_COPY_FILE_RANGE` on the input file's home node.
 *
 * Runs initially on the `RemoteListener` thread: if the file is committed or firable with
 * `offset_in + count` bytes already stored, replies immediately via
 * `serve_remote_copy_file_range_request()`. Otherwise acquires a `CapioFileGuard` and spawns a
 * `ThreadManager` waiter so the listener thread never blocks waiting for producer writes.
 *
 * @param path_in Virtual path of the input file stored on this home node.
 * @param dest Node name of the peer server hosting the client.
 * @param tid `RemoteReplies` correlation ID echoed back in the reply.
 * @param fd_in Client input descriptor echoed back in the reply.
 * @param fd_out Client output descriptor echoed back in the reply.
 * @param offset_in Input byte offset to read from.
 * @param offset_out Output byte offset echoed back in the reply.
 * @param count Requested byte count to copy.
 */
inline void handle_remote_copy_file_range_data(const std::filesystem::path &path_in,
                                               const std::string &dest, const int tid,
                                               const int fd_in, const int fd_out,
                                               const off64_t offset_in, const off64_t offset_out,
                                               const off64_t count) {
    START_LOG(gettid(), "call(path_in=%s, dest=%s, tid=%d, offset_in=%ld, count=%ld)",
              path_in.c_str(), dest.c_str(), tid, offset_in, count);

    CapioFile &c_file = storage_manager->get(path_in);
    const auto serve  = [path_in, dest, tid, fd_in, fd_out, offset_in, offset_out, count] {
        const auto file = storage_manager->tryGet(path_in);
        if (!file) {
            serve_remote_copy_file_range_request(tid, fd_in, fd_out, offset_in, offset_out, count,
                                                 0, 0, true, dest, nullptr);
            return;
        }
        CapioFile &c_file    = file->get();
        const off64_t nbytes = remote_reply_size(c_file, offset_in);
        c_file.useData(offset_in, nbytes, [&](char *data) {
            serve_remote_copy_file_range_request(tid, fd_in, fd_out, offset_in, offset_out, count,
                                                 nbytes, c_file.getStoredSize(),
                                                 c_file.isCommitted(), dest, data);
        });
    };

    const bool data_available = offset_in + count <= c_file.getStoredSize();
    if (c_file.isCommitted() || (CapioCLEngine::get().isFirable(path_in) && data_available)) {
        serve();
        return;
    }
    LOG("Waiting on a separate thread for the data of the input");
    auto guarded_file = storage_manager->createFileGuard(path_in);
    if (!guarded_file) {
        serve();
        return;
    }
    thread_manager().startWaiter(
        thread_name("copy_file_range", path_in, dest, "its data"),
        [guarded_file = std::move(*guarded_file), offset_in, count, serve]() mutable {
            guarded_file.waitForData(offset_in + count);
            guarded_file.reset();
            if (!thread_manager().stopped()) {
                serve();
            }
        });
}

/**
 * @brief Receive the remote input bytes into the local cache and finish copying to the output
 * file, waking the waiting client.
 *
 * Runs on the `RemoteListener` thread after `remote_replies->arrived()` maps the reply ID back
 * to the local client @p tid.
 *
 * @param source Home node name that sent the input bytes.
 * @param tid Thread ID of the blocked local client.
 * @param fd_in Client input file descriptor.
 * @param fd_out Client output file descriptor.
 * @param offset_in Starting byte offset in the input file.
 * @param offset_out Starting byte offset in the output file.
 * @param count Requested number of bytes to copy.
 * @param nbytes Number of input bytes attached to the reply from @p source.
 * @param file_size Total stored size of the input file on @p source.
 * @param complete `true` if the input file is committed on @p source.
 */
inline void handle_remote_copy_file_range_reply(const std::string &source, const int tid,
                                                const int fd_in, const int fd_out,
                                                const off64_t offset_in, const off64_t offset_out,
                                                const off64_t count, const off64_t nbytes,
                                                const off64_t file_size, const bool complete) {
    START_LOG(gettid(), "call(source=%s, tid=%d, offset_in=%ld, nbytes=%ld, complete=%s)",
              source.c_str(), tid, offset_in, nbytes, complete ? "true" : "false");

    const CSCopyFileRange_t copy{tid,
                                 fd_in,
                                 fd_out,
                                 offset_in,
                                 offset_out,
                                 count,
                                 storage_manager->getPath(tid, fd_in),
                                 storage_manager->getPath(tid, fd_out)};
    CapioFile &c_file_in = storage_manager->get(copy.path_in);

    c_file_in.createBuffer(copy.path_in, false);
    c_file_in.setRealFileSize(file_size);
    c_file_in.read(source, offset_in, nbytes);
    c_file_in.setCommitted(complete);

    copy_file_range_data(copy);
}

/**
 * @brief Parse and dispatch `CAPIO_SERVER_REQUEST_COPY_FILE_RANGE` on the `RemoteListener` thread.
 *
 * Wire content: `"<id> <fd_in> <fd_out> <offset_in> <offset_out> <count> <path_in>"`.
 *
 * @param request Decoded remote request from the client's server.
 */
inline void remote_copy_file_range_handler(const RemoteRequest &request) {
    int tid, fd_in, fd_out, path_start = 0;
    off64_t offset_in, offset_out, count;
    if (sscanf(request.get_content(), "%d %d %d %ld %ld %ld %n", &tid, &fd_in, &fd_out, &offset_in,
               &offset_out, &count, &path_start) < 6 ||
        path_start == 0) {
        return;
    }
    handle_remote_copy_file_range_data(request.get_content() + path_start, request.get_source(),
                                       tid, fd_in, fd_out, offset_in, offset_out, count);
}

/**
 * @brief Parse and dispatch `CAPIO_SERVER_REQUEST_COPY_FILE_RANGE_REPLY` on the `RemoteListener`
 * thread.
 *
 * Wire content:
 * `"<id> <fd_in> <fd_out> <offset_in> <offset_out> <count> <nbytes> <file_size> <complete>"`,
 * followed by `<nbytes>` of input file payload. If the request ID is no longer registered in
 * `RemoteReplies`, discards the attached payload via `discard_file()`.
 *
 * @param request Decoded remote reply from the input file's home node.
 */
inline void remote_copy_file_range_reply_handler(const RemoteRequest &request) {
    int id, fd_in, fd_out, complete;
    off64_t offset_in, offset_out, count, nbytes, file_size;
    sscanf(request.get_content(), "%d %d %d %ld %ld %ld %ld %ld %d", &id, &fd_in, &fd_out,
           &offset_in, &offset_out, &count, &nbytes, &file_size, &complete);
    const auto tid = remote_replies->arrived(id);
    if (!tid) {
        discard_file(request.get_source(), nbytes);
        return;
    }
    handle_remote_copy_file_range_reply(request.get_source(), *tid, fd_in, fd_out, offset_in,
                                        offset_out, count, nbytes, file_size, complete);
}

#endif // CAPIO_SERVER_REMOTE_HANDLERS_COPY_FILE_RANGE_HPP
