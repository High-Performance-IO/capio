/**
 * @file read.cpp
 * @brief Implementation of the `CAPIO_REQUEST_READ` and `CAPIO_REQUEST_READ_FS` client request
 * handlers and local read helper.
 */
#include "handlers.hpp"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "client-manager/manager.hpp"
#include "remote/backend.hpp"
#include "remote/home_node_service.hpp"
#include "remote/requests.hpp"
#include "storage/file/guard.hpp"
#include "storage/fs_manager.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/fs_root.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

namespace {
/// @brief Serializes local memory-variant reads so descriptor offset updates stay consistent.
std::mutex local_read_mutex;

/**
 * @brief Serve a local memory-variant read, zero-filling any sparse holes in its range.
 *
 * Clamps `read_end` to the file size when @p file_complete is `true`, updates the descriptor
 * offset before sending the reply (so an immediate client `close()` cannot race), and streams the
 * payload on `capio_read_tid_<tid>`.
 *
 * @param tid client thread ID
 * @param fd client file descriptor
 * @param process_offset starting byte offset of the read
 * @param count requested byte count
 * @param file_complete `true` if the file is committed or read by its producer
 * @param c_file local `CapioFile` being read
 */
void serve_read(const int tid, const int fd, const off64_t process_offset, const off64_t count,
                const bool file_complete, CapioFile &c_file) {
    const off64_t end_of_read = process_offset + count;
    const off64_t read_end =
        file_complete ? std::min(end_of_read, c_file.getFileSize()) : end_of_read;
    if (read_end <= process_offset) {
        client_manager->replyToClient(tid, process_offset);
        return;
    }

    const off64_t bytes_read    = read_end - process_offset;
    const off64_t end_of_sector = c_file.getSectorEnd(process_offset);
    auto reply                  = [&](const char *data) {
        // The offset is stored before the reply: the client may close fd as soon as it answers.
        storage_manager->setFileOffset(tid, fd, read_end);
        client_manager->replyToClientWithData(tid, read_end, data, bytes_read);
    };

    if (end_of_sector >= read_end) {
        c_file.createBuffer(c_file.path(), false);
        if (c_file.getBufSize() < read_end) {
            c_file.expandBuffer(read_end);
        }
        c_file.useData(process_offset, bytes_read, reply);
        return;
    }

    const auto sectors   = c_file.getSectors();
    off64_t required_end = process_offset;
    bool has_data        = false;
    for (const auto &[start, end] : sectors) {
        if (end <= process_offset || start >= read_end) {
            continue;
        }
        has_data     = true;
        required_end = std::max(required_end, std::min(end, read_end));
    }

    std::vector<char> data(static_cast<size_t>(bytes_read), 0);
    if (has_data) {
        c_file.createBuffer(c_file.path(), false);
        if (c_file.getBufSize() < required_end) {
            c_file.expandBuffer(required_end);
        }
        for (const auto &[start, end] : sectors) {
            if (end <= process_offset || start >= read_end) {
                continue;
            }
            const off64_t data_start = std::max(process_offset, start);
            const off64_t data_end   = std::min(end, read_end);
            if (data_start < data_end) {
                c_file.copyData(data_start, data.data() + (data_start - process_offset),
                                data_end - data_start);
            }
        }
    }
    reply(data.data());
}
} // namespace

void handle_pending_read(int tid, int fd, long int process_offset, long int count) {
    START_LOG(gettid(), "call(tid=%d, fd=%d, process_offset=%ld, count=%ld)", tid, fd,
              process_offset, count);

    const std::filesystem::path &path = storage_manager->getPath(tid, fd);
    if (path.empty()) {
        LOG("The file was removed during the wait");
        client_manager->replyToClient(tid, CAPIO_REPLY_BAD_DESCRIPTOR);
        return;
    }
    CapioFile &c_file = storage_manager->get(path);
    serve_read(tid, fd, process_offset, count, c_file.isCommitted(), c_file);
}

void handle_local_read(int tid, int fd, off64_t count, bool is_prod) {
    START_LOG(gettid(), "call(tid=%d, fd=%d, count=%ld, is_prod=%s)", tid, fd, count,
              is_prod ? "true" : "false");

    const std::lock_guard<std::mutex> lg(local_read_mutex);
    const std::filesystem::path &path = storage_manager->getPath(tid, fd);
    CapioFile &c_file                 = storage_manager->get(path);
    off64_t process_offset            = storage_manager->getFileOffset(tid, fd);

    // The answers of a read that waits: when it is over, and when it is released
    const auto pending_read = [tid, fd, process_offset, count] {
        handle_pending_read(tid, fd, process_offset, count);
    };
    const auto end_of_file = [tid, process_offset] {
        client_manager->replyToClient(tid, process_offset);
    };

    // if a process is the producer of a file, then the file is always complete for that process
    const bool file_complete = c_file.isCommitted() || is_prod;

    if (!(file_complete || CapioCLEngine::get().isFirable(path))) {
        // wait for file to be completed and then do what is done inside handle pending read
        LOG("Data is not available yet. Starting async thread to wait for file availability");
        auto guarded_file = storage_manager->createFileGuard(path);
        if (!guarded_file) {
            client_manager->replyToClient(tid, CAPIO_REPLY_BAD_DESCRIPTOR);
            return;
        }
        auto guard = std::make_shared<CapioFileGuard>(std::move(*guarded_file));
        thread_manager().startReleasable(
            thread_name("read", path, tid, "its commit"), end_of_file,
            [guarded_file = std::move(guard)]() mutable {
                guarded_file->waitForCommit();
                guarded_file
                    .reset(); // before the answer: a removal waits for it, with the storage locked
            },
            pending_read);
        return;
    }

    LOG("Data can be served. Condition met: %s %s", file_complete ? "c_file.is_complete()" : "",
        CapioCLEngine::get().isFirable(path) ? "CapioCLEngine::get().isFirable(path)" : "");

    const off64_t end_of_sector = c_file.getSectorEnd(process_offset);
    const bool sector_not_found = end_of_sector == CAPIO_SECTOR_NOT_FOUND;

    // The file is still being written and the requested range is not fully available, either
    // because no sector holds data at this offset yet (CAPIO_SECTOR_NOT_FOUND) or because the
    // read goes beyond the end of the sector that holds it. In both cases this is not the end of
    // the file: wait for the data or the commit before serving the read.
    if ((sector_not_found || process_offset + count > end_of_sector) && !file_complete) {
        LOG("Mode is NO_UPDATE, but %s. Awaiting for data on a separate thread before sending "
            "it to client",
            sector_not_found ? "no sector holds data at this offset yet"
                             : "the read goes beyond the end of the available sector");
        auto guarded_file = storage_manager->createFileGuard(path);
        if (!guarded_file) {
            client_manager->replyToClient(tid, CAPIO_REPLY_BAD_DESCRIPTOR);
            return;
        }
        auto guard = std::make_shared<CapioFileGuard>(std::move(*guarded_file));
        thread_manager().startReleasable(
            thread_name("read", path, tid, "its data"), end_of_file,
            [guarded_file = std::move(guard), end = process_offset + count]() mutable {
                guarded_file->waitForData(end);
                guarded_file.reset(); // see above
            },
            pending_read);
        return;
    }

    serve_read(tid, fd, process_offset, count, file_complete, c_file);
}

void handle_read(int tid, int fd, off64_t count) {
    START_LOG(gettid(), "call(tid=%d, fd=%d, count=%ld)", tid, fd, count);

    const std::filesystem::path &path = storage_manager->getPath(tid, fd);
    if (path.empty()) {
        LOG("The client has no such descriptor");
        client_manager->replyToClient(tid, CAPIO_REPLY_BAD_DESCRIPTOR);
        return;
    }
    const std::string &app_name = client_manager->getAppName(tid);
    bool is_prod =
        CapioCLEngine::get().isProducer(path, app_name) || client_manager->isProducer(tid, path);

    LOG("Is producer= %s", is_prod ? "TRUE" : "FALSE");

    serve_when_file_exists("read", path, tid, is_prod, [path, tid, fd, count](bool prod) {
        storage_manager->get(path).serve(tid, fd, count, prod);
    });
}

void read_handler(const char *const str) {
    int tid, fd;
    off64_t count;
    sscanf(str, "%d %d %ld", &tid, &fd, &count);
    handle_read(tid, fd, count);
}

void read_fs_handler(const char *const str) {
    int tid, fd;
    off64_t end_of_read;
    if (sscanf(str, "%d %d %ld", &tid, &fd, &end_of_read) != 3) {
        return;
    }
    const std::filesystem::path path = fs_storage_manager->getPath(client_manager->getPid(tid), fd);

    // Reply -1 when the client will never have to wait for this file, so that it stops asking:
    // the descriptor is unknown to the server (so it is not a CAPIO file), it is a directory, it is
    // excluded, or the caller is the one writing it.
    if (std::error_code error;
        path.empty() || std::filesystem::is_directory(fs_root().real(path), error) ||
        CapioCLEngine::get().isExcluded(path) || FsStorageManager::isProducer(tid, path)) {
        client_manager->replyToClient(tid, -1);
        return;
    }

    if (const auto size = FsStorageManager::readable(path, end_of_read)) {
        client_manager->replyToClient(tid, *size);
        return;
    }
    const auto size = std::make_shared<off64_t>(0);
    thread_manager().startReleasable(
        thread_name("read", path, tid, "its data"),
        // Released, the client reads what is there now, and asks again at the next read
        [tid] { client_manager->replyToClient(tid, 0); },
        [path, end_of_read, size] { *size = fs_storage_manager->waitForData(path, end_of_read); },
        [tid, size] { client_manager->replyToClient(tid, *size); });
}
