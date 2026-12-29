#include <algorithm>
#include <atomic>
#include <cstdio>
#include <dirent.h>
#include <filesystem>
#include <iterator>
#include <list>
#include <map>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "common/dirent.hpp"
#include "common/requests.hpp"
#include "remote/home_node_service.hpp"
#include "storage/capio_file.hpp"
#include "storage/capio_file_guard.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/common.hpp"
#include "utils/filesystem.hpp"
#include "utils/fs_root.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"
#include "utils/shared_mutex.hpp"
#include "utils/types.hpp"

void StorageManager::addDirectoryEntry(const pid_t tid, const std::filesystem::path &file_path,
                                       const std::string &dir, const ManagerDirEntryType type) {

    START_LOG(gettid(), "call(file_path=%s, dir=%s, type=%d)", file_path.c_str(), dir.c_str(),
              type);

    // The entry's own type: "." and ".." are directories, and a regular entry is whatever
    // file_path is. The directory that holds the entries is always a directory.
    unsigned char d_type = DT_DIR;
    if (type == REGULAR_ENTRY) {
        const auto entry = tryGet(file_path);
        d_type           = !entry ? DT_UNKNOWN : entry->get().isDirectory() ? DT_DIR : DT_REG;
    }

    linux_dirent64 ld;
    ld.d_ino = std::hash<std::string>{}(file_path);
    std::filesystem::path file_name;
    if (type == REGULAR_ENTRY) {
        file_name = file_path.filename();
        LOG("FILENAME: %s", file_name.c_str());
    } else if (type == DOT_ENTRY) {
        file_name = ".";
    } else {
        file_name = "..";
    }

    strcpy(ld.d_name, file_name.c_str());
    LOG("FILENAME LD: %s", ld.d_name);
    ld.d_reclen = sizeof(linux_dirent64);

    CapioFile &c_file = get(dir);
    const std::lock_guard directories_lock(_mutex_directories);
    c_file.createBuffer(dir, true);
    if (type == REGULAR_ENTRY && c_file.hasDirectoryEntry(file_name)) {
        client_manager->registerProducedFile(tid, dir);
        return;
    }
    ld.d_type = d_type;
    c_file.addDirectoryEntry(ld);
    c_file.markModified();
    c_file.incrementDirectoryFileCount();
    client_manager->registerProducedFile(tid, dir);
    // The rule is that of the directory: its files may have another one
    if (c_file.getCurrentDirectoryFileCount() >= c_file.getDirectoryExpectedFileCount() &&
        CapioCLEngine::get().getCommitRule(dir) == capiocl::commitRules::ON_N_FILES) {
        c_file.setCommitted();
    }
}
void StorageManager::make() { storage_manager = new StorageManager(); }

StorageManager::StorageManager() {
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_STATUS, "initialization completed.");
}

StorageManager::~StorageManager() {

    const auto file_descriptors = getFileDescriptors();

    std::lock_guard lg1(_mutex_opened_fd_map);
    std::lock_guard lg2(_mutex_storage);

    for (auto &[tid, fds] : file_descriptors) {
        for (const auto &fd : fds) {
            _removeFromTid(tid, fd);
        }
    }
    CALF_PRINT_COLOR(CALF_CLI_LEVEL_INFO, "teardown completed.");
}

std::optional<std::reference_wrapper<CapioFile>>
StorageManager::tryGet(const std::filesystem::path &path) const {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    const shared_lock_guard slg(_mutex_storage);
    if (const auto it = _storage.find(path); it == _storage.end()) {
        LOG("File %s was not found in files_metadata. returning empty object", path.c_str());
        return {};
    } else {
        LOG("File found. returning contained item");
        return {const_cast<CapioFile &>(it->second)};
    }
}

std::optional<CapioFileGuard>
StorageManager::createFileGuard(const std::filesystem::path &path) const {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    const shared_lock_guard slg(_mutex_storage);
    const auto it = _storage.find(path);
    if (it == _storage.end()) {
        return {};
    }
    return std::optional<CapioFileGuard>(std::in_place, it->second);
}

CapioFile &StorageManager::get(const std::filesystem::path &path) const {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    const shared_lock_guard slg(_mutex_storage);
    if (_storage.find(path) == _storage.end()) {
        ERR_EXIT("File %s was not found in local storage", path.c_str());
    }

    return const_cast<CapioFile &>(_storage.at(path));
}
CapioFile &StorageManager::get(const pid_t pid, const int fd) const {
    START_LOG(gettid(), "call(pid=%d, fd=%d)", pid, fd);
    const shared_lock_guard slg(_mutex_opened_fd_map);

    if (_opened_fd_map[pid].find(fd) == _opened_fd_map[pid].end()) {
        ERR_EXIT("File descriptor %d is not opened for process with tid %d", fd, pid);
    }

    return *_opened_fd_map[pid][fd]._pointer;
}

const std::filesystem::path &StorageManager::getPath(const pid_t tid, const int fd) const {
    static const std::filesystem::path unknown;
    const shared_lock_guard slg(_mutex_opened_fd_map);
    // Not operator[]: it would add a descriptor that the client does not have
    const auto client = _opened_fd_map.find(tid);
    if (client == _opened_fd_map.end()) {
        return unknown;
    }
    const auto descriptor = client->second.find(fd);
    return descriptor == client->second.end() ? unknown : descriptor->second._path;
}

std::vector<int> StorageManager::getFileDescriptors(const pid_t tid) const {
    const shared_lock_guard slg(_mutex_opened_fd_map);
    std::vector<int> fds;
    for (const auto &[file_descriptor, _] : _opened_fd_map[tid]) {
        fds.push_back(file_descriptor);
    }
    return fds;
}

std::unordered_map<int, std::vector<int>> StorageManager::getFileDescriptors() const {
    const shared_lock_guard slg(_mutex_opened_fd_map);
    std::unordered_map<int, std::vector<int>> tid_fd_pairs;
    for (auto &[thread_id, opened_files] : _opened_fd_map) {
        for (auto &[file_descriptor, _] : opened_files) {
            tid_fd_pairs[thread_id].push_back(file_descriptor);
        }
    }
    return tid_fd_pairs;
}

off64_t StorageManager::setFileOffset(const pid_t tid, const int fd, const off64_t offset) const {
    START_LOG(gettid(), "call(tid=%d, fd=%d, offset=%ld)", tid, fd, offset);

    const std::lock_guard lg(_mutex_opened_fd_map);
    return *_opened_fd_map[tid][fd]._offset = offset;
}

off64_t StorageManager::getFileOffset(const int tid, const int fd) const {
    const shared_lock_guard slg(_mutex_opened_fd_map);
    return *_opened_fd_map[tid][fd]._offset;
}

void StorageManager::rename(const std::filesystem::path &oldpath,
                            const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(oldpath=%s, newpath=%s)", oldpath.c_str(), newpath.c_str());

    const std::lock_guard lg(_mutex_opened_fd_map);
    const std::lock_guard storage_lock(_mutex_storage);

    for (auto &[thread_id, opened_files] : _opened_fd_map) {
        for (auto &[file_descriptor, capio_file_repr] : opened_files) {
            if (capio_file_repr._path == oldpath) {
                capio_file_repr._path = newpath;
            }
        }
    }

    auto node  = _storage.extract(oldpath);
    node.key() = newpath;
    node.mapped().setPath(newpath);
    _storage.insert(std::move(node));
}

std::string StorageManager::namelessKey() {
    static std::atomic<unsigned long> count = 0;
    return "left:" + std::to_string(++count);
}

std::optional<std::reference_wrapper<CapioFile>>
StorageManager::resolve(const std::filesystem::path &path, const bool ask_servers) {
    if (auto c_file = tryGet(path)) {
        return c_file;
    }
    auto home = home_node_service->getHome(path);
    if (!home && ask_servers) {
        home = home_node_service->lookup(path);
    }
    if (!home) {
        return {};
    }
    return addFile(path);
}

CapioFile &StorageManager::addFile(const std::filesystem::path &path, const size_t init_size) {
    return _add(path, false, init_size);
}

CapioFile &StorageManager::addFile(const std::filesystem::path &path) {
    return _add(path, false, initialFileSize(path));
}

CapioFile &StorageManager::addDirectory(const std::filesystem::path &path) {
    return _add(path, true, CAPIO_DEFAULT_DIR_INITIAL_SIZE);
}

size_t StorageManager::initialFileSize(const std::filesystem::path &path) {
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    return CapioCLEngine::get().getInitialSize(path);
}

CapioFile &StorageManager::_add(const std::filesystem::path &path, bool is_dir, size_t init_size) {

    START_LOG(gettid(), "call(path=%s, is_dir=%s, init_size=%ld)", path.c_str(),
              is_dir ? "true" : "false", init_size);

    std::string shm_name = path;
    std::replace(shm_name.begin(), shm_name.end(), '/', '_');

    auto n_file        = CapioCLEngine::get().getDirectoryFileCount(path);
    // A file kept on the file system goes under the real directory of "/": without one (no -r, no
    // file system streaming client), every file stays in memory
    auto permanent     = CapioCLEngine::get().isPermanent(path) && fs_root().known();
    auto n_close_count = CapioCLEngine::get().getCommitCloseCount(path);

    if (n_file > 1) {
        // NOTE: This is probably because it needs to be filled even when dealing with directories
        init_size = CAPIO_DEFAULT_DIR_INITIAL_SIZE;
    }

    {
        const std::lock_guard lg(_mutex_storage);
        const auto [it, added] =
            _storage.try_emplace(path, is_dir, n_file, permanent, init_size, n_close_count);
        if (added) {
            it->second.setPath(path);
        }
    }
    return _storage[path];
}

void StorageManager::dup(const pid_t tid, const int old_fd, const int new_fd) {
    START_LOG(gettid(), "call(old_fd=%d, new_fd=%d)", old_fd, new_fd);
    const std::lock_guard lg(_mutex_opened_fd_map);

    _opened_fd_map[tid][new_fd]._path    = _opened_fd_map[tid][old_fd]._path;
    _opened_fd_map[tid][new_fd]._pointer = _opened_fd_map[tid][old_fd]._pointer;
    _opened_fd_map[tid][new_fd]._offset  = _opened_fd_map[tid][old_fd]._offset;

    _opened_fd_map[tid][new_fd]._pointer->open();
    _opened_fd_map[tid][new_fd]._pointer->addFd(tid, new_fd);
}

void StorageManager::clone(const pid_t parent_tid, const pid_t child_tid) {
    START_LOG(gettid(), "call(parent_tid=%d, child_tid=%d)", parent_tid, child_tid);
    const auto file_descriptors = getFileDescriptors(parent_tid);

    std::lock_guard lg_opened_fd_map(_mutex_opened_fd_map);
    std::lock_guard lg_storage(_mutex_storage);

    for (const auto &fd : file_descriptors) {
        const auto path   = _opened_fd_map[parent_tid][fd]._path;
        const auto offset = *_opened_fd_map[parent_tid][fd]._offset;

        _addNewFdToStorage(child_tid, fd, path, false);
        _addNewFdToMap(child_tid, fd, path, offset);
    }
}

std::vector<std::filesystem::path> StorageManager::getPaths() const {
    const shared_lock_guard slg(_mutex_storage);
    std::vector<std::filesystem::path> paths;
    paths.reserve(_storage.size());
    for (const auto &[file_path, _] : _storage) {
        paths.emplace_back(file_path);
    }
    return paths;
}

std::pair<std::vector<StorageManager::FileInfo>, bool>
StorageManager::files(const std::string &prefix, const size_t limit) const {
    START_LOG(gettid(), "call(prefix=%s, limit=%zu)", prefix.c_str(), limit);
    const shared_lock_guard slg(_mutex_storage); // the files are not removed meanwhile
    std::map<std::string_view, const CapioFile *> first;
    bool more = false;
    for (const auto &[path, c_file] : _storage) {
        if (path.compare(0, prefix.size(), prefix) == 0) {
            first.emplace(path, &c_file);
            if (first.size() > limit) {
                first.erase(std::prev(first.end()));
                more = true;
            }
        }
    }
    std::vector<FileInfo> files;
    files.reserve(first.size());
    for (const auto &[path, c_file] : first) {
        off64_t stored = 0;
        for (const auto &[start, end] : c_file->getSectors()) {
            stored += end - start;
        }
        files.push_back({std::string(path), c_file->isDirectory(), c_file->isCommittedNow(),
                         std::max(c_file->getRealFileSize(), c_file->getFileSize()), stored,
                         c_file->getFds()});
    }
    return {std::move(files), more};
}

std::optional<StorageManager::FileBytes>
StorageManager::peek(const std::string &path, const off64_t offset, const off64_t count) const {
    START_LOG(gettid(), "call(path=%s, offset=%ld, count=%ld)", path.c_str(), offset, count);
    const shared_lock_guard slg(_mutex_storage); // the file is not removed meanwhile
    const auto it = _storage.find(path);
    if (it == _storage.end()) {
        return std::nullopt;
    }
    const CapioFile &c_file = it->second;
    if (c_file.isDirectory()) {
        throw std::runtime_error(path + " is a directory");
    }
    return FileBytes{std::max(c_file.getRealFileSize(), c_file.getFileSize()),
                     c_file.peekData(offset, count)};
}

void StorageManager::remove(const std::filesystem::path &name) {
    // A copy: name may be one of the descriptor table (getPath), which this erases
    const std::filesystem::path path = name;
    START_LOG(gettid(), "call(path=%s)", path.c_str());
    const CapioFile &c_file = get(path);

    {
        std::lock_guard lg(_mutex_opened_fd_map);
        for (auto &[tid, fd] : c_file.getFds()) {
            _removeFromTid(tid, fd);
        }
    }

    {
        const std::lock_guard lg(_mutex_storage);
        _storage.erase(path);
    }
}
void StorageManager::_removeFromTid(const pid_t tid, const int fd) {
    START_LOG(gettid(), "call(tid=%d, fd=%d)", tid, fd);
    if (_opened_fd_map[tid][fd]._path.empty()) {
        LOG("PATH is empty. returning");
        return;
    }

    _opened_fd_map[tid][fd]._pointer->removeFd(tid, fd);
    _opened_fd_map[tid].erase(fd);
}

void StorageManager::removeFromTid(const pid_t tid, const int fd) {
    START_LOG(gettid(), "call(tid=%d, fd=%d)", tid, fd);
    const std::lock_guard lg(_mutex_opened_fd_map);
    _removeFromTid(tid, fd);
}

void StorageManager::_addNewFdToMap(const pid_t tid, const int fd,
                                    const std::filesystem::path &path, off64_t offset) {
    _opened_fd_map[tid][fd]._path    = path;
    _opened_fd_map[tid][fd]._pointer = &_storage[path];
    _opened_fd_map[tid][fd]._offset  = std::make_shared<off64_t>(offset);
}

void StorageManager::_addNewFdToStorage(const pid_t tid, const int fd,
                                        const std::filesystem::path &path,
                                        const bool register_open = true) {
    if (register_open) {
        _storage[path].open();
    }
    _storage[path].addFd(tid, fd);
}

void StorageManager::addFileToTid(const pid_t tid, const int fd, const std::filesystem::path &path,
                                  const off64_t offset) {
    START_LOG(gettid(), "call(tid=%d, fd=%d, path=%s, offset=%ld)", tid, fd, path.c_str(), offset);

    {
        const std::lock_guard lg(_mutex_storage);
        _addNewFdToStorage(tid, fd, path);
    }

    {
        const std::lock_guard lg(_mutex_opened_fd_map);
        _addNewFdToMap(tid, fd, path, offset);
    }
}

off64_t StorageManager::createDirectory(const pid_t tid, const std::filesystem::path &path) {
    START_LOG(tid, "call(path=%s)", path.c_str());

    // Whether this server has the directory, not whether some server has it: the other servers
    // announce theirs, and a directory created there is created here too when a client asks.
    if (!tryGet(path)) {
        CapioFile &c_file = addDirectory(path);
        if (c_file.isFirstWrite()) {
            c_file.registerFirstWrite();
            // "/", the CAPIO_DIR of the clients, is local to every server, and the registration of
            // parents stops there
            if (path == "/") {
                home_node_service->learn(path, backend->get_node_name());
            } else {
                home_node_service->setHome(path);
                updateDirectory(tid, path);
            }
            addDirectoryEntry(tid, path, path, DOT_ENTRY);
            const auto &parent_dir = get_parent_dir_path(path);
            addDirectoryEntry(tid, parent_dir, path, DOT_DOT_ENTRY);
        }
        return 0;
    }
    return 1;
}

namespace {
/// Ask @p home, the home of the directory that holds @p file_path, to add or remove its entry
/// (@p code is CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_ADD or _REMOVE): "<path of the file>"
void send_directory_entry(const int code, const std::filesystem::path &file_path,
                          const std::string &home) {
    START_LOG(gettid(), "call(code=%d, file_path=%s, home=%s)", code, file_path.c_str(),
              home.c_str());
    char header[8];
    snprintf(header, sizeof(header), "%04d ", code);
    const std::string message = header + file_path.native();
    backend->send_request(message.c_str(), static_cast<int>(message.size() + 1), home);
}

/// Send the entry of @p file_path to every server but this one. It is for the directory that
/// every server holds, the root: none of them is its home.
void broadcast_directory_entry(const int code, const std::filesystem::path &file_path) {
    for (const auto &node : backend->get_nodes()) {
        if (node != backend->get_node_name()) {
            send_directory_entry(code, file_path, node);
        }
    }
}
} // namespace

void StorageManager::removeFromDirectory(const std::filesystem::path &file_path) {
    START_LOG(gettid(), "call(file_path=%s)", file_path.c_str());
    const auto dir = get_parent_dir_path(file_path);
    if (const auto home = home_node_service->getHome(dir);
        home && *home != backend->get_node_name()) {
        send_directory_entry(CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_REMOVE, file_path, *home);
        return;
    }
    if (dir == "/") {
        broadcast_directory_entry(CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_REMOVE, file_path);
    }
    removeLocalDirectoryEntry(file_path);
}

void StorageManager::removeLocalDirectoryEntry(const std::filesystem::path &file_path) {
    START_LOG(gettid(), "call(file_path=%s)", file_path.c_str());
    if (const auto c_dir = tryGet(get_parent_dir_path(file_path))) {
        const std::lock_guard lock(_mutex_directories);
        c_dir->get().removeDirectoryEntry(file_path.filename());
    }
}

void StorageManager::addRemoteDirectoryEntry(const std::filesystem::path &file_path) {
    START_LOG(gettid(), "call(file_path=%s)", file_path.c_str());
    const auto dir = get_parent_dir_path(file_path);
    if (!tryGet(dir)) {
        LOG("Directory %s is not held by this server: entry ignored", dir.c_str());
        return;
    }
    // No client of this server created the file: -1 registers it as nobody's product.
    addDirectoryEntry(-1, file_path, dir, REGULAR_ENTRY);
}

void StorageManager::updateDirectory(const pid_t tid, const std::filesystem::path &file_path) {
    START_LOG(gettid(), "call(file_path=%s)", file_path.c_str());
    const auto &dir = get_parent_dir_path(file_path);

    // A directory made through another server, its home: this server keeps a stand-in for it, an
    // entry that never becomes its home and holds no entries, and the new entry goes to the home.
    // getdents of the stand-in reads the home's listing, so every server lists the one directory.
    // The root is the exception: every server holds it, none is its home, and lookup() would take
    // the answer of another server for its home.
    const auto local = tryGet(dir);
    const auto known = home_node_service->getHome(dir);
    if (dir != "/" && (known ? *known != backend->get_node_name() : !local)) {
        // lookup() may ask the other servers, for a directory this server has never heard of
        if (const auto home = known ? known : home_node_service->lookup(dir);
            home && *home != backend->get_node_name()) {
            if (!local) {
                LOG("Directory %s is at %s: stand-in created", dir.c_str(), home->c_str());
                addDirectory(dir);
            }
            home_node_service->learn(dir, *home);
            send_directory_entry(CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_ADD, file_path, *home);
            return;
        }
    }

    // A directory that exists on the file system without having been created through CAPIO (e.g.
    // by an application that ran before the server started): register it, and its parents,
    // instead of failing on the missing entry.
    if (!tryGet(dir)) {
        createDirectory(tid, dir);
    }
    if (CapioFile &c_file = get(dir.c_str()); c_file.isFirstWrite()) {
        c_file.registerFirstWrite();
        home_node_service->setHome(dir);
    }
    // Each server lists its own root: tell the others that it has the file
    if (dir == "/") {
        broadcast_directory_entry(CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_ADD, file_path);
    }
    addDirectoryEntry(tid, file_path, dir, REGULAR_ENTRY);
}
