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
#include "storage/capio_file.hpp"
#include "storage/capio_file_guard.hpp"
#include "storage/fs_storage_manager.hpp"
#include "storage/manager.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"
#include "utils/types.hpp"

/// Run @p operation once the file has a home, on a thread that waits for it. @p released answers
/// the client if the thread is released: without it, it cannot be
inline void after_home_is_known(const char *request, const std::filesystem::path &path, int tid,
                                const char *reason, std::function<void()> operation,
                                std::function<void()> released = nullptr) {
    thread_manager().startReleasable(
        thread_name(request, path, tid, reason), std::move(released),
        [path] { home_node_service->waitForHome(path); }, std::move(operation));
}

/// Serve a client with @p operation(is_prod) on the file at @p path. A client that does not
/// produce a file waits for it to have a home.
inline void serve_when_file_exists(const char *request, const std::filesystem::path &path, int tid,
                                   bool is_prod, std::function<void(bool)> operation) {
    if (!is_prod && !home_node_service->getHome(path)) {
        after_home_is_known(request, path, tid, "its creation", [operation] { operation(false); });
        return;
    }
    operation(is_prod);
}

/**
 * @brief Blocking compatibility wrapper for directory waits
 * @param wait_size required directory size
 * @param wait_tid client thread
 * @param wait_fd client descriptor
 * @param wait_count requested entry count
 * @param wait_c_file directory to wait for
 */
inline void wait_for_dirent_data(off64_t wait_size, int wait_tid, int wait_fd, int wait_count,
                                 CapioFile &wait_c_file);
/**
 * @brief Wait for directory data with a guard, then serve by path
 * @param wait_size required directory size
 * @param wait_tid client thread
 * @param wait_fd client descriptor
 * @param wait_count requested entry count
 * @param wait_path virtual path of the directory
 * @param guarded_file guard that keeps the directory alive during the wait
 */
inline void wait_for_dirent_data(off64_t wait_size, int wait_tid, int wait_fd, int wait_count,
                                 const std::filesystem::path &wait_path,
                                 CapioFileGuard &guarded_file);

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

/**
 * @brief Blocking compatibility wrapper for wait_for_dirent_data()
 * @param wait_size required directory size
 * @param wait_tid client thread
 * @param wait_fd client descriptor
 * @param wait_count requested entry count
 * @param wait_c_file directory to wait for
 */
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
 * Record that @p tid wrote the bytes [@p offset, @p end_of_write) of @p path, once
 * CapioFile::read() has put them in @p c_file, which made them readable: @p tid becomes a producer
 * of the file, and the first write publishes the location of the file and adds it to its directory.
 * If another server is the home, the data is sent to it. Every handler that puts data into a file
 * calls it, as write_handler and copy_file_range_handler do. It does not move the file offset of
 * the writer.
 *
 * @param tid thread that wrote the data
 * @param path path of the file written
 * @param c_file the file written, whose buffer already holds the data
 * @param offset start of the data written
 * @param end_of_write end of the data written, excluded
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
 * Copy the data the input holds at the position of @p copy, up to its count, and reply to the
 * client with the number of bytes copied, 0 at the end of the input. The caller has already waited
 * for the data, as a read would.
 *
 * @param copy copy request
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

/// @brief For each thread, the beginning of a long path it is sending: the parts received so far,
/// joined together, waiting for the request that carries the rest
inline std::unordered_map<pid_t, std::string> path_parts;

/// @brief CAPIO_REQUEST_PATH_PART, "tid part": the next part of the path of the next request of
/// that thread. Appended to what was received before; no reply.
inline void path_part_handler(const char *const str) {
    int tid, consumed = 0;
    if (sscanf(str, "%d%n", &tid, &consumed) == 1 && str[consumed] == ' ') {
        path_parts[tid] += str + consumed + 1;
    }
}

/// @brief Answer a stat of client @p tid that has no file to describe: @p reason is -1 or
/// CAPIO_REPLY_EXCLUDED
inline void send_no_stat(const int tid, const off64_t reason) {
    struct stat statbuf{};
    statbuf.st_size = reason;
    client_manager->replyToClient(tid, statbuf);
}

/**
 * @brief The path of a request, exactly as the client sent it.
 *
 * @param tid the thread that sent the request
 * @param str the request, without its code
 * @param consumed where the arguments of the request end in @p str (from sscanf's %n): the path is
 * what follows. If thread @p tid sent the beginning of the path in CAPIO_REQUEST_PATH_PART
 * requests, those parts are put in front of it, and forgotten.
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

/// @brief Normalize a path sent by an FS client the way the server stores paths: lexically
/// normal, with no trailing slash
inline std::string fs_normal_path(const std::string_view sent) {
    auto path = std::filesystem::path(sent).lexically_normal().string();
    while (path.size() > 1 && path.back() == '/') {
        path.pop_back();
    }
    return path;
}

/// @brief The path of a request of the FS variant, whose arguments end at @p consumed
inline std::string fs_request_path(const pid_t tid, const char *str, const int consumed) {
    return fs_normal_path(request_text(tid, str, consumed));
}

#endif // CAPIO_SERVER_UTILS_COMMON_HPP
