/**
 * @file common.hpp
 * @brief Shared server-side helpers for client request handlers (waits, dirents, copies, paths).
 *
 * Contains legacy free helper functions shared across client request handlers: waiting for file
 * creation/home discovery, formatting and streaming `linux_dirent64` directory entries, recording
 * written byte ranges, executing server-side `copy_file_range`, and reassembling/normalizing
 * path-bearing client requests.
 */
#ifndef CAPIO_SERVER_UTILS_COMMON_HPP
#define CAPIO_SERVER_UTILS_COMMON_HPP

#include <functional>
#include <iomanip>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>

#include "calf/StlLogger.h"
#include "capiocl_adapter.hpp"
#include "client-manager/manager.hpp"
#include "common/dirent.hpp"
#include "remote/home_node_service.hpp"
#include "remote/requests.hpp"
#include "storage/file/file.hpp"
#include "storage/file/guard.hpp"
#include "storage/fs_manager.hpp"
#include "storage/manager.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"
#include "utils/types.hpp"

/**
 * @brief Run an operation on a waiter thread once a file's home server is known.
 *
 * Starts a waiter through ThreadManager::startReleasable() that blocks in
 * `HomeNodeService::waitForHome(path)` before invoking @p operation. If @p released is non-null, a
 * control-service `RELEASE` command can invoke @p released immediately and suppress @p operation;
 * if null, the waiter is non-releasable.
 *
 * @param request Request name used to format the waiter label.
 * @param path Virtual path of the file whose home is awaited.
 * @param tid Client thread identifier waiting for the reply.
 * @param reason Short human-readable wait reason for thread_name().
 * @param operation Callback executed once the home node is resolved (unless released/cancelled).
 * @param released Optional callback that answers the client immediately on `RELEASE`.
 */
inline void after_home_is_known(const char *request, const std::filesystem::path &path, int tid,
                                const char *reason, std::function<void()> operation,
                                std::function<void()> released = nullptr) {
    thread_manager().startReleasable(
        thread_name(request, path, tid, reason), std::move(released),
        [path] { home_node_service->waitForHome(path); }, std::move(operation));
}

/**
 * @brief Run a client operation on a file once it exists, waiting for creation if needed.
 *
 * Producers and files whose home is already known invoke @p operation immediately with @p is_prod.
 * Non-producers targeting a file without a known home spawn a non-releasable waiter via
 * after_home_is_known() and later invoke @p operation with `false`.
 *
 * @param request Request name used to format the waiter label if waiting is required.
 * @param path Virtual path of the file.
 * @param tid Client thread identifier.
 * @param is_prod Whether the client is a CAPIO-CL producer of @p path.
 * @param operation Callback receiving a boolean indicating whether the client is a producer.
 */
inline void serve_when_file_exists(const char *request, const std::filesystem::path &path, int tid,
                                   bool is_prod, std::function<void(bool)> operation) {
    if (!is_prod && !home_node_service->getHome(path)) {
        after_home_is_known(request, path, tid, "its creation", [operation] { operation(false); });
        return;
    }
    operation(is_prod);
}

/**
 * @brief Blocking compatibility wrapper for waiting on directory entries by `CapioFile` reference.
 *
 * Acquires a CapioFileGuard for @p wait_c_file via StorageManager::createFileGuard() and delegates
 * to the guarded wait_for_dirent_data() overload. Replies with `CAPIO_REPLY_BAD_DESCRIPTOR` if the
 * directory has already been removed.
 *
 * @param wait_size Minimum stored byte size required in the directory buffer.
 * @param wait_tid Client thread identifier.
 * @param wait_fd Client file descriptor.
 * @param wait_count Requested buffer size in bytes.
 * @param wait_c_file Directory file to wait on.
 */
inline void wait_for_dirent_data(off64_t wait_size, int wait_tid, int wait_fd, int wait_count,
                                 CapioFile &wait_c_file);

/**
 * @brief Wait for additional directory entries while holding a CapioFileGuard, then serve by path.
 *
 * Releases @p guarded_file immediately after `waitForData()` returns, re-validates the client
 * descriptor and path lookup in StorageManager, and forwards available entries via
 * send_dirent_to_client(). Exits without replying if ThreadManager::stopped() is true.
 *
 * @param wait_size Minimum stored byte size required in the directory buffer.
 * @param wait_tid Client thread identifier.
 * @param wait_fd Client file descriptor.
 * @param wait_count Requested buffer size in bytes.
 * @param wait_path Virtual path of the directory.
 * @param guarded_file Guard keeping the directory alive across the wait; reset on return.
 */
inline void wait_for_dirent_data(off64_t wait_size, int wait_tid, int wait_fd, int wait_count,
                                 const std::filesystem::path &wait_path,
                                 CapioFileGuard &guarded_file);

/**
 * @brief Send available `linux_dirent64` entries for an open directory or wait for more entries.
 *
 * Copies complete `linux_dirent64` records within `[offset, offset + count)` from @p c_file,
 * updates the descriptor offset, and replies with data. When no entries are ready yet and a
 * non-producer is reading an uncommitted firable directory, spawns a guarded waiter thread calling
 * wait_for_dirent_data(); otherwise replies with @p offset (end of directory).
 *
 * @param tid Client thread identifier.
 * @param fd Open client file descriptor for the directory.
 * @param c_file In-memory directory `CapioFile`.
 * @param offset Current byte offset within the directory stream.
 * @param count Requested maximum number of bytes to return.
 */
inline void send_dirent_to_client(int tid, int fd, CapioFile &c_file, off64_t offset,
                                  off64_t count) {
    START_LOG(gettid(), "call(tid=%d, fd=%d, offset=%ld, count=%ld)", tid, fd, offset, count);

    struct linux_dirent64 *dir_entity;

    int first_entry     = static_cast<int>(offset / sizeof(linux_dirent64));
    off64_t end_of_read = std::min(offset + count, c_file.getStoredSize());
    int last_entry      = static_cast<int>(end_of_read / sizeof(linux_dirent64));
    off64_t actual_size = (last_entry - first_entry) * static_cast<off64_t>(sizeof(linux_dirent64));

    if (actual_size > 0) {
        auto dirents = std::make_unique<linux_dirent64[]>(last_entry - first_entry);
        std::vector<linux_dirent64> stored(last_entry - first_entry);
        c_file.copyData(first_entry * static_cast<off64_t>(sizeof(linux_dirent64)),
                        reinterpret_cast<char *>(stored.data()), actual_size);

        for (int i = first_entry; i < last_entry; i++) {
            dir_entity           = &stored[i - first_entry];
            auto &current_dirent = dirents[i - first_entry];

            current_dirent.d_reclen = sizeof(linux_dirent64);
            current_dirent.d_ino    = dir_entity->d_ino;
            current_dirent.d_off    = (i + 1) * current_dirent.d_reclen;
            current_dirent.d_type   = dir_entity->d_type;
            strcpy(current_dirent.d_name, dir_entity->d_name);

            LOG("DIRENT NAME: %s - TARGET NAME: %s", dir_entity->d_name, current_dirent.d_name);
        }

        client_manager->replyToClientWithData(
            tid, offset + actual_size, reinterpret_cast<const char *>(dirents.get()), actual_size);
        storage_manager->setFileOffset(tid, fd, offset + actual_size);
        return;
    }

    // A consumer of a directory that is not committed waits for more entries. Its producer has
    // already added every entry it will add before reading it, so it reads the end of the
    // directory instead, as std::filesystem::remove_all does after removing the entries.
    const auto &path_to_check = storage_manager->getPath(tid, fd);
    if (!c_file.isCommitted() && CapioCLEngine::get().isFirable(path_to_check) &&
        !CapioCLEngine::get().isProducer(path_to_check, client_manager->getAppName(tid))) {
        LOG("File %s has mode no_update and not enough data is available", path_to_check.c_str());
        auto guarded_file = storage_manager->createFileGuard(path_to_check);
        if (!guarded_file) {
            client_manager->replyToClient(tid, CAPIO_REPLY_BAD_DESCRIPTOR);
            return;
        }
        const off64_t wait_size = (last_entry + 1) * sizeof(linux_dirent64);
        thread_manager().startWaiter(thread_name("getdents", path_to_check, tid, "its entries"),
                                     [path = path_to_check, guarded_file = std::move(*guarded_file),
                                      wait_size, tid, fd, count]() mutable {
                                         wait_for_dirent_data(wait_size, tid, fd, count, path,
                                                              guarded_file);
                                     });
        return;
    }

    client_manager->replyToClient(tid, offset);
}

inline void wait_for_dirent_data(const off64_t wait_size, const int wait_tid, const int wait_fd,
                                 const int wait_count, const std::filesystem::path &wait_path,
                                 CapioFileGuard &guarded_file) {
    const auto current_size = storage_manager->getFileOffset(wait_tid, wait_fd);
    if (thread_manager().stopped()) {
        guarded_file.reset();
        return;
    }
    guarded_file.waitForData(wait_size);
    guarded_file.reset();
    if (thread_manager().stopped()) {
        return;
    }
    if (storage_manager->getPath(wait_tid, wait_fd).empty()) {
        client_manager->replyToClient(wait_tid, CAPIO_REPLY_BAD_DESCRIPTOR);
        return;
    }
    const auto file = storage_manager->tryGet(wait_path);
    if (!file) {
        client_manager->replyToClient(wait_tid, CAPIO_REPLY_BAD_DESCRIPTOR);
        return;
    }
    START_LOG(gettid(), "call(wait_size=%d, current_size = %ld, wait_fd=%d, wait_count=%d)",
              wait_size, current_size, wait_fd, wait_count);
    LOG("New capio file size = %ld", file->get().getStoredSize());
    send_dirent_to_client(wait_tid, wait_fd, file->get(), current_size, wait_count);
}

inline void wait_for_dirent_data(const off64_t wait_size, const int wait_tid, const int wait_fd,
                                 const int wait_count, CapioFile &wait_c_file) {
    const std::filesystem::path path = wait_c_file.path();
    auto guarded_file                = storage_manager->createFileGuard(path);
    if (!guarded_file) {
        client_manager->replyToClient(wait_tid, CAPIO_REPLY_BAD_DESCRIPTOR);
        return;
    }
    wait_for_dirent_data(wait_size, wait_tid, wait_fd, wait_count, path, *guarded_file);
}

/**
 * @brief Check whether a string represents a base-10 integer accepted by `std::strtol`.
 * @param s String to inspect.
 * @return True if @p s is non-empty and consumed completely as a base-10 integer.
 */
inline bool is_int(const std::string &s) {
    START_LOG(gettid(), "call(%s)", s.c_str());
    bool res = false;
    if (!s.empty()) {
        char *p;
        strtol(s.c_str(), &p, 10);
        res = *p == 0;
    }
    return res;
}

/**
 * @brief Record written bytes in a file, publish creation, and forward to a remote home if needed.
 *
 * Records that @p tid wrote the byte range `[offset, end_of_write)` of @p path once
 * `CapioFile::read()` has placed them into @p c_file: @p tid is registered as a producer, the
 * first write publishes the file's location and directory entry, and remote homes receive the
 * forwarded data. Does not advance the writer's file descriptor offset.
 *
 * @param tid Client thread that wrote the data.
 * @param path Virtual path of the written file.
 * @param c_file Target file whose buffer already contains the written bytes.
 * @param offset Inclusive start byte offset of the write.
 * @param end_of_write Exclusive end byte offset of the write.
 */
inline void register_written_data(const int tid, const std::filesystem::path &path,
                                  CapioFile &c_file, const off64_t offset,
                                  const off64_t end_of_write) {
    START_LOG(gettid(), "call(tid=%d, path=%s, offset=%ld, end_of_write=%ld)", tid, path.c_str(),
              offset, end_of_write);

    client_manager->registerProducedFile(tid, path);
    // A producer on another server than the home sends the home what it writes
    (void) c_file.claimCreation(tid);
    c_file.markModified();
    c_file.forwardData(offset, end_of_write);
}

/**
 * @brief Copy available contiguous input bytes to the output file and reply with the byte count.
 *
 * Copies up to `copy.count` bytes within the contiguous sector starting at `copy.offset_in`,
 * records the write via register_written_data(), and replies to `copy.tid` with the number of
 * bytes copied (`0` at EOF). Assumes the caller has already waited for data availability.
 *
 * @param copy Copy request descriptor.
 */
inline void copy_file_range_data(const CSCopyFileRange_t &copy) {
    START_LOG(gettid(), "call(tid=%d, path_in=%s, path_out=%s, offset_in=%ld, count=%ld)", copy.tid,
              copy.path_in.c_str(), copy.path_out.c_str(), copy.offset_in, copy.count);

    const CapioFile &c_file_in  = storage_manager->get(copy.path_in);
    const off64_t end_of_sector = c_file_in.getSectorEnd(copy.offset_in);
    const off64_t bytes_copied  = end_of_sector == CAPIO_SECTOR_NOT_FOUND
                                      ? 0
                                      : std::min(copy.count, end_of_sector - copy.offset_in);

    if (bytes_copied > 0) {
        CapioFile &c_file_out      = storage_manager->get(copy.path_out);
        const off64_t end_of_write = copy.offset_out + bytes_copied;
        c_file_out.createBuffer(copy.path_out, !c_file_out.remoteHome());
        c_file_out.read(c_file_in, copy.offset_in, copy.offset_out, bytes_copied);
        register_written_data(copy.tid, copy.path_out, c_file_out, copy.offset_out, end_of_write);
    }
    LOG("copied %ld bytes", bytes_copied);
    client_manager->replyToClient(copy.tid, bytes_copied);
}

/*
 * Requests that carry a path, in both variants, put the path last: "<tid> <arguments> <path>".
 * A handler reads the numbers with sscanf, using %n to learn where they end, and then calls
 * request_text, which returns everything after that point as the path. This way the path can
 * contain spaces.
 *
 * A path longer than a request is sent in parts (see path_request in the client): first one or
 * more CAPIO_REQUEST_PATH_PART requests with the beginning of the path, then the request itself
 * with the end. path_part_handler stores the parts by thread, and request_text puts them back in
 * front of the end of the path.
 *
 * Requests on an open file send the descriptor instead of the path.
 */

/// @brief Per-client buffer accumulating `CAPIO_REQUEST_PATH_PART` prefixes until the final
/// request arrives and request_text() consumes the entry.
inline std::unordered_map<pid_t, std::string> path_parts;

/**
 * @brief Handle `CAPIO_REQUEST_PATH_PART` by appending a path chunk for a client thread.
 *
 * Parses `<tid> <chunk>` and appends `<chunk>` to `path_parts[tid]` without sending a reply.
 *
 * @param str Request payload following the request code.
 */
inline void path_part_handler(const char *const str) {
    int tid, consumed = 0;
    if (sscanf(str, "%d%n", &tid, &consumed) == 1 && str[consumed] == ' ') {
        path_parts[tid] += str + consumed + 1;
    }
}

/**
 * @brief Reply to a client `stat` request when no file metadata can be returned.
 *
 * Sends a zeroed `struct stat` with `st_size` set to @p reason (e.g. `-1` or
 * `CAPIO_REPLY_EXCLUDED`).
 *
 * @param tid Client thread identifier.
 * @param reason Negative sentinel status code stored in `statbuf.st_size`.
 */
inline void send_no_stat(const int tid, const off64_t reason) {
    struct stat statbuf{};
    statbuf.st_size = reason;
    client_manager->replyToClient(tid, statbuf);
}

/**
 * @brief Extract and reassemble the path argument from a path-last client request.
 *
 * Prepends and erases any buffered `CAPIO_REQUEST_PATH_PART` chunks for @p tid, then appends the
 * trailing substring of @p str starting after the separator space at @p consumed.
 *
 * @param tid Client thread that sent the request.
 * @param str Request payload after its request code.
 * @param consumed Byte offset where preceding numeric arguments ended (from `sscanf`'s `%n`).
 * @return Full reassembled path text as sent by the client.
 */
inline std::string request_text(const pid_t tid, const char *str, const int consumed) {
    std::string text;
    if (const auto parts = path_parts.find(tid); parts != path_parts.end()) {
        text = std::move(parts->second);
        path_parts.erase(parts);
    }
    // %n stops right after the last number, so the path starts after one space
    text += str[consumed] == ' ' ? str + consumed + 1 : str + consumed;
    return text;
}

/**
 * @brief Normalize an FS-variant virtual path to the server's canonical form.
 *
 * Applies `std::filesystem::path::lexically_normal()` and strips any trailing `/` except for `/`.
 *
 * @param sent Raw virtual path sent by an FS-variant client.
 * @return Lexically normalized path with no trailing slash (except root `/`).
 */
inline std::string fs_normal_path(const std::string_view sent) {
    auto path = std::filesystem::path(sent).lexically_normal().string();
    while (path.size() > 1 && path.back() == '/') {
        path.pop_back();
    }
    return path;
}

/**
 * @brief Extract, reassemble, and normalize the path of an FS-variant client request.
 *
 * @param tid Client thread that sent the request.
 * @param str Request payload after its request code.
 * @param consumed Byte offset where preceding numeric arguments ended (from `sscanf`'s `%n`).
 * @return Reassembled and lexically normalized virtual path.
 */
inline std::string fs_request_path(const pid_t tid, const char *str, const int consumed) {
    return fs_normal_path(request_text(tid, str, consumed));
}

#endif // CAPIO_SERVER_UTILS_COMMON_HPP
