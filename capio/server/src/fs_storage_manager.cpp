/**
 * @file fs_storage_manager.cpp
 * @brief Implementation of FsStorageManager and FS-variant directory-counting helpers.
 */

#include "storage/fs_manager.hpp"

#include "storage/directory_entry_formatter.hpp"
#include "utils/fs_root.hpp"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstring>
#include <pthread.h>
#include <thread>

#include <dirent.h>
#include <sys/stat.h>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"
#include "capiocl.hpp"
#include "capiocl/engine.h"
#include "client-manager/manager.hpp"
#include "common/constants.hpp"
#include "common/path.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/filesystem.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

namespace {

/**
 * @brief Erase every entry in @p map whose key path is equal to or below @p path.
 * @tparam Map Associative container keyed by virtual path string.
 * @param map Container to prune in place.
 * @param path Virtual file or directory prefix.
 */
template <typename Map> void erase_at_or_below(Map &map, const std::string &path) {
    for (auto entry = map.begin(); entry != map.end();) {
        entry = is_at_or_below(entry->first, path) ? map.erase(entry) : std::next(entry);
    }
}

/**
 * @brief Re-key every entry in @p map at or below @p from so it sits under @p to.
 * @tparam Map Associative container keyed by virtual path string.
 * @param map Container to update in place.
 * @param from Old virtual path prefix.
 * @param to New virtual path prefix.
 */
template <typename Map>
void move_at_or_below(Map &map, const std::string &from, const std::string &to) {
    Map moved;
    for (auto entry = map.begin(); entry != map.end();) {
        if (is_at_or_below(entry->first, from)) {
            moved.emplace(to + entry->first.substr(from.size()), std::move(entry->second));
            entry = map.erase(entry);
        } else {
            ++entry;
        }
    }
    map.merge(moved);
}

/// @brief Fixed byte size of one `linux_dirent64` record.
constexpr off64_t RECORD = sizeof(linux_dirent64);

/**
 * @brief Reply with `KERNEL_LISTS_MARKER` so the client delegates directory listing to the kernel.
 * @param tid Client thread ID awaiting the `getdents` reply.
 * @param offset Current directory stream offset.
 * @param count Maximum byte count requested by the client.
 */
void reply_kernel_lists(const pid_t tid, const off64_t offset, const off64_t count) {
    const off64_t size = count < RECORD ? 0 : RECORD;
    client_manager->replyToClientWithData(
        tid, offset + size, reinterpret_cast<const char *>(KERNEL_LISTS_MARKER.data()), size);
}

/**
 * @brief Count visible entries in @p directory on disk, excluding `.`, `..`, and CAPIO-CL tokens.
 * @param directory Virtual path of the directory.
 * @return Entry count on success, or `-1` if the directory cannot be iterated.
 */
long count_entries(const std::filesystem::path &directory) {
    std::error_code error;
    std::filesystem::directory_iterator entry(fs_root().real(directory), error);
    long count = 0;
    while (!error && entry != std::filesystem::directory_iterator()) {
        count += !is_forbidden_path(entry->path().filename().native());
        entry.increment(error);
    }
    return error ? -1 : count;
}

/**
 * @brief Check whether an `on_n_files` directory is committed, committing it if its N entries
 * exist.
 *
 * May block on CAPIO-CL queries, so only background waiter threads may call it.
 *
 * @param directory Virtual path of the directory.
 * @return True if the directory has reached its expected entry count, no longer exists, or is
 * already committed in CAPIO-CL.
 */
bool is_directory_committed(const std::filesystem::path &directory) {
    const long expected = CapioCLEngine::get().getDirectoryFileCount(directory);
    const long entries  = count_entries(directory);
    if (entries >= expected) {
        CapioCLEngine::get().setCommitted(directory);
    }
    return entries < 0 || entries >= expected || CapioCLEngine::get().isCommitted(directory);
}

} // namespace

void FsStorageManager::make() { fs_storage_manager = new FsStorageManager(); }

FsStorageManager::FsStorageManager() {
    // The root given with -r. Without it, the CAPIO_DIR of the first client becomes the root (see
    // handshake_named_handler).
    if (const auto &root = RuntimeConfiguration::get().getRoot(); !root.empty()) {
        fs_root().set(root);
    }
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_STATUS, "initialization completed.");
}

FsStorageManager::~FsStorageManager() {
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_WARNING, "teardown completed.");
}

bool FsStorageManager::isProducer(const pid_t tid, const std::filesystem::path &path) {
    return CapioCLEngine::get().isProducer(path, client_manager->getAppName(tid)) ||
           client_manager->isProducer(tid, path);
}

bool FsStorageManager::waitsForCreation(const pid_t tid, const std::filesystem::path &path) {
    if (isProducer(tid, path) || CapioCLEngine::get().isExcluded(path)) {
        return false;
    }
    return !RuntimeConfiguration::get().hasConfig() ||
           CapioCLEngine::get().isConsumer(path, client_manager->getAppName(tid));
}

bool FsStorageManager::isDeclared(const std::filesystem::path &path) {
    return !RuntimeConfiguration::get().hasConfig() ||
           !CapioCLEngine::get().getConsumers(path).empty() ||
           !CapioCLEngine::get().getProducers(path).empty();
}

void FsStorageManager::commit(const std::filesystem::path &path) {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    if (_failed_closes.count(path) == 0) {
        CapioCLEngine::get().setCommitted(path);
    }
}

void FsStorageManager::applyOnClose(const std::filesystem::path &path, const long n_closes) {
    const auto &engine = CapioCLEngine::get();
    if (_failed_closes.count(path) != 0 ||
        engine.getCommitRule(path) != capiocl::commitRules::ON_CLOSE) {
        return;
    }
    if (engine.getCommitCloseCount(path) <= 1) {
        commit(path); // what increaseCloseCount does, without asking first
        return;
    }
    // Counting asks the other nodes, so it runs on its own thread: a task, that the server waits
    // for before it exits
    thread_manager().startTask(
        "count of " + std::to_string(n_closes) + " close(s) of " + path.string(), [path, n_closes] {
            try {
                for (long i = 0; i < n_closes; ++i) {
                    if (CapioCLEngine::get().increaseCloseCount(path)) {
                        break;
                    }
                }
            } catch (const std::exception &exception) {
                CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR, "Could not count a close of %s: %s",
                                 path.c_str(), exception.what());
            }
        });
}

void FsStorageManager::countClose(const std::filesystem::path &path) {
    ++_close_counts[path];
    applyOnClose(path, 1);
}

void FsStorageManager::closed(const pid_t tid, const std::filesystem::path &path) {
    START_LOG(gettid(), "call(tid=%d, path=%s)", tid, path.c_str());
    if (!CapioCLEngine::get().isExcluded(path) && isProducer(tid, path)) {
        countClose(path);
    }
}

void FsStorageManager::addFileToPid(const pid_t pid, const int fd,
                                    const std::filesystem::path &path) {
    START_LOG(gettid(), "call(pid=%d, fd=%d, path=%s)", pid, fd, path.c_str());
    _fd_table.add(pid, fd, path);
}

void FsStorageManager::dup(const pid_t pid, const int old_fd, const int new_fd) {
    START_LOG(gettid(), "call(pid=%d, old_fd=%d, new_fd=%d)", pid, old_fd, new_fd);
    _fd_table.dup(pid, old_fd, new_fd);
}

std::string FsStorageManager::getPath(const pid_t pid, const int fd) const {
    return _fd_table.getPath(pid, fd);
}

bool FsStorageManager::ownsDescriptor(const pid_t pid, const int fd) const {
    return _fd_table.owns(pid, fd);
}

void FsStorageManager::closed(const pid_t tid, const pid_t pid, const int fd, const int error) {
    START_LOG(gettid(), "call(tid=%d, pid=%d, fd=%d, error=%d)", tid, pid, fd, error);
    {
        const std::lock_guard lock(_listings_mutex);
        _listings.erase({pid, fd});
    }
    const bool known_process = _fd_table.hasProcess(pid);
    const auto path          = _fd_table.remove(pid, fd);
    if (!path) {
        if (known_process) {
            LOG("Descriptor %d of process %d is not known", fd, pid);
        }
        return;
    }
    if (error != 0) {
        closeFailed(tid, *path, error);
    } else {
        closed(tid, *path);
    }
}

void FsStorageManager::closeFailed(const pid_t tid, const std::filesystem::path &path,
                                   const int error) {
    _failed_closes[path] = error;
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_ERROR,
                     "Closing %s failed in thread %d (%s): data was lost, so the file will not be "
                     "committed and its consumers will wait",
                     path.c_str(), tid, strerror(error));
}

void FsStorageManager::forgetHistory(const std::string &path) {
    erase_at_or_below(_close_counts, path);
    erase_at_or_below(_failed_closes, path);
    erase_at_or_below(_new_entries, path);
    _fd_table.forgetAtOrBelow(path);
    client_manager->forgetProducedFiles(path);
}

void FsStorageManager::moveHistory(const std::string &from, const std::string &to) {
    move_at_or_below(_close_counts, from, to);
    move_at_or_below(_failed_closes, from, to);
    move_at_or_below(_new_entries, from, to);
    _fd_table.moveAtOrBelow(from, to);
    client_manager->renameProducedFiles(from, to);
}

void FsStorageManager::rename(const pid_t tid, const std::string &from, const bool from_capio,
                              const std::string &to, const bool to_capio) {
    START_LOG(gettid(), "call(tid=%d, from=%s, to=%s)", tid, from.c_str(), to.c_str());
    // The rename replaces whatever was at the new name, so forget it. Then move the old name's
    // history to the new name, or forget it if the file has left CAPIO_DIR.
    if (to_capio) {
        forgetHistory(to);
    }
    if (from_capio) {
        to_capio ? moveHistory(from, to) : forgetHistory(from);
    }
    if (!to_capio || CapioCLEngine::get().isExcluded(to)) {
        return;
    }
    // The new name is a new entry of its directory, and so is everything inside it if it is a
    // directory. Count them for on_n_files directories.
    noteNewEntry(to);
    std::error_code error;
    const bool is_directory = std::filesystem::is_directory(fs_root().real(to), error);
    if (is_directory) {
        for (std::filesystem::recursive_directory_iterator entry(fs_root().real(to), error), end;
             !error && entry != end; entry.increment(error)) {
            noteNewEntry(fs_root().virtualPath(entry->path()));
        }
    }
    if (!from_capio) {
        // CAPIO never saw this file being written, so count the move into CAPIO_DIR as its close
        client_manager->registerProducedFile(tid, to);
        countClose(to);
        return;
    }
    if (!client_manager->hasProducer(to) && !is_directory) {
        // Nobody produces the file any more (e.g. mv after the producer exited): the renaming
        // process becomes its producer, so the file is committed when it exits
        client_manager->registerProducedFile(tid, to);
    }
    // Apply the commit rule of each new name, using the closes counted under the old one
    for (const auto &[path, count] : _close_counts) {
        if (count > 0 && is_at_or_below(path, to)) {
            applyOnClose(path, count);
        }
    }
}

void FsStorageManager::noteNewEntry(const std::filesystem::path &path) {
    const auto directory = path.parent_path();
    if (CapioCLEngine::get().getCommitRule(directory) != capiocl::commitRules::ON_N_FILES) {
        return;
    }
    auto &created = _new_entries[directory];
    if (created.committed) {
        return;
    }
    created.names.insert(path.filename());
    const long expected = CapioCLEngine::get().getDirectoryFileCount(directory);
    if (static_cast<long>(created.names.size()) >= expected &&
        count_entries(directory) >= expected) {
        commit(directory);
        created = {{}, true};
    }
}

void FsStorageManager::list(const pid_t tid, const pid_t pid, const int fd, const off64_t offset,
                            const off64_t count) {
    const std::string path = getPath(pid, fd);
    START_LOG(gettid(), "call(tid=%d, fd=%d, path=%s, offset=%ld)", tid, fd, path.c_str(), offset);
    // Decided here: CAPIO-CL's count of entries and the producers are for the request thread only
    const auto &engine = CapioCLEngine::get();
    if (engine.getCommitRule(path) != capiocl::commitRules::ON_N_FILES || engine.isExcluded(path) ||
        isProducer(tid, path)) {
        reply_kernel_lists(tid, offset, count);
        return;
    }
    const std::pair key{pid, fd};
    if (offset == 0) {
        // A new listing, or rewinddir: list the directory as it is now
        const std::lock_guard lock(_listings_mutex);
        _listings.erase(key);
    }
    thread_manager().startWaiter(
        thread_name("listing", path, tid, "its entries"),
        [this, tid, key, path, offset, count, as_it_grows = engine.isFirable(path)] {
            serveListing(tid, key, path, offset, count, as_it_grows);
        });
}

void FsStorageManager::serveListing(const pid_t tid, const std::pair<pid_t, int> key,
                                    const std::string &path, const off64_t offset,
                                    const off64_t count, const bool as_it_grows) {
    auto backoff = thread_manager().pollBackoff();
    for (bool first_pass = true;; first_pass = false) {
        if (!first_pass) {
            backoff.wait();
        }
        const bool committed = is_directory_committed(path);
        // A committed directory no longer changes: the kernel lists it, unless the server is half
        // way through returning it
        if (committed && (offset == 0 || !as_it_grows)) {
            reply_kernel_lists(tid, offset, count);
            return;
        }
        if (!as_it_grows) {
            continue; // update mode: wait for the commit
        }
        if (std::vector<linux_dirent64> records;
            nextEntries(key, path, offset, count, committed, records)) {
            const auto size = static_cast<off64_t>(records.size()) * RECORD;
            client_manager->replyToClientWithData(
                tid, offset + size, reinterpret_cast<const char *>(records.data()), size);
            return;
        }
    }
}

bool FsStorageManager::nextEntries(const std::pair<pid_t, int> key, const std::string &path,
                                   const off64_t offset, const off64_t count, const bool committed,
                                   std::vector<linux_dirent64> &records) {
    // Read before the lock: it may be slow
    const auto found = DirectoryEntryFormatter::read(fs_root().real(path));
    const std::lock_guard lock(_listings_mutex);
    if (committed && _listings.count(key) == 0) {
        return true; // dropped at its end, after the commit
    }
    auto &listing = _listings[key];
    for (const auto &record : found) {
        if (listing.names.insert(record.d_name).second) {
            listing.entries.push_back(record);
        }
    }
    records = DirectoryEntryFormatter::slice(listing.entries, offset, count);
    if (records.empty()) {
        if (!committed) {
            return false; // no new entry yet
        }
        _listings.erase(key); // read to the end after the commit: nothing more to keep
    }
    return true;
}

void FsStorageManager::waitForCreation(const std::filesystem::path &path) const {
    std::error_code error;
    auto backoff = thread_manager().pollBackoff();
    while (!std::filesystem::exists(fs_root().real(path), error)) {
        backoff.wait();
    }
}

std::optional<off64_t> FsStorageManager::readable(const std::filesystem::path &path,
                                                  const off64_t end_of_read) {
    if (!CapioCLEngine::get().isFirable(path)) {
        return std::nullopt;
    }
    std::error_code error;
    const auto size = std::filesystem::file_size(fs_root().real(path), error);
    if (error || size < static_cast<uintmax_t>(end_of_read)) {
        return std::nullopt;
    }
    return static_cast<off64_t>(size);
}

off64_t FsStorageManager::waitForData(const std::filesystem::path &path,
                                      const off64_t end_of_read) const {
    auto backoff = thread_manager().pollBackoff();
    for (;;) {
        if (const auto size = readable(path, end_of_read)) {
            return *size;
        }
        if (CapioCLEngine::get().isCommitted(path)) {
            return -1;
        }
        backoff.wait();
    }
}

off64_t FsStorageManager::waitForConsent(const std::filesystem::path &path) const {
    const auto &engine = CapioCLEngine::get();
    auto backoff       = thread_manager().pollBackoff();
    for (;;) {
        if (std::error_code error; std::filesystem::exists(fs_root().real(path), error)) {
            // Directories are never committed, except those with an on_n_files rule
            const bool by_entries = engine.getCommitRule(path) == capiocl::commitRules::ON_N_FILES;
            if ((std::filesystem::is_directory(fs_root().real(path), error) && !by_entries) ||
                !isDeclared(path)) {
                return 0;
            }
            if (engine.isFirable(path) ||
                (by_entries ? is_directory_committed(path) : engine.isCommitted(path))) {
                return 1;
            }
        }
        backoff.wait();
    }
}
