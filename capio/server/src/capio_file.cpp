#include "server/include/storage/capio_file.hpp"

#include <cstring>
#include <stdexcept>

#include "common/dirent.hpp"

#include "calf/StdOutLogger.h"
#include "calf/StlLogger.h"

#include "../include/storage/file_buffer.hpp"
#include "client-manager/client_manager.hpp"
#include "handlers.hpp"
#include "remote/backend.hpp"
#include "remote/home_node_service.hpp"
#include "server/include/utils/common.hpp"
#include "storage/capio_remote_file.hpp"
#include "storage/manager.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/filesystem.hpp"
#include "utils/fs_root.hpp"
#include "utils/server_state.hpp"
#include "utils/shared_mutex.hpp"

CapioFile::CapioFile() = default;

CapioFile::CapioFile(const bool directory, const unsigned int n_files_expected,
                     const bool permanent, const off64_t init_size,
                     const unsigned int n_close_expected)
    : _requested_size(init_size), _commit_tracker(n_files_expected, n_close_expected),
      _directory(directory), _permanent(permanent), _metadata(directory) {}

CapioFile::CapioFile(const bool directory, const bool permanent, const off64_t init_size,
                     const unsigned int n_close_expected)
    : _requested_size(init_size), _commit_tracker(n_close_expected), _directory(directory),
      _permanent(permanent), _metadata(directory) {}

CapioFile::~CapioFile() {
    START_LOG(gettid(), "call()");
    LOG("Deleting capio_file");
    std::unique_lock lock(_mutex);
    _removed = true;
    _committed_cv.notify_all();
    _data_avail_cv.notify_all();
    _no_waiters_cv.wait(lock, [this] { return _waiters == 0; });
}

CapioFile::Waiter::Waiter(const CapioFile &file) : _file(&file) {
    const std::lock_guard lock(_file->_mutex);
    ++_file->_waiters;
}

CapioFile::Waiter::Waiter(Waiter &&other) noexcept
    : _file(other._file), _active(std::exchange(other._active, false)) {}

CapioFile::Waiter::~Waiter() { reset(); }

void CapioFile::Waiter::reset() {
    if (!_active) {
        return;
    }
    _active = false;
    const std::lock_guard lock(_file->_mutex); // held to notify: the file may be destroyed after it
    --_file->_waiters;
    _file->_no_waiters_cv.notify_all();
}

CapioFile &CapioFile::Waiter::file() {
    if (!_active) {
        throw std::logic_error("a reset CapioFile::Waiter cannot be inspected");
    }
    return const_cast<CapioFile &>(*_file);
}

const CapioFile &CapioFile::Waiter::file() const {
    if (!_active) {
        throw std::logic_error("a reset CapioFile::Waiter cannot be inspected");
    }
    return *_file;
}

void CapioFile::Waiter::waitForCommit() const {
    if (!_active) {
        throw std::logic_error("a moved-from CapioFile::Waiter cannot wait");
    }
    std::unique_lock lock(_file->_mutex);
    _file->_committed_cv.wait(lock, [this] { return _file->_committed || _file->_removed; });
}

void CapioFile::Waiter::waitForData(const off64_t offset) const {
    if (!_active) {
        throw std::logic_error("a moved-from CapioFile::Waiter cannot wait");
    }
    std::unique_lock lock(_file->_mutex);
    _file->_data_avail_cv.wait(lock, [this, offset] {
        return _file->_getStoredSize() >= offset || _file->_committed || _file->_removed;
    });
}

const std::filesystem::path &CapioFile::path() const { return _path; }

void CapioFile::setPath(const std::filesystem::path &path) { _path = path; }

std::optional<std::string> CapioFile::remoteHome() const {
    const auto home = home_node_service->getHome(_path);
    if (home && *home != backend->get_node_name()) {
        return home;
    }
    return {};
}

void CapioFile::forwardData(const off64_t offset, const off64_t end) const {
    if (const auto home = remoteHome()) {
        CapioRemoteFile(_path, *home).forwardData(*this, offset, end);
    }
}

void CapioFile::create() const {
    if (const auto home = remoteHome()) {
        CapioRemoteFile(_path, *home).create();
    }
}

void CapioFile::forwardClose() const {
    if (const auto home = remoteHome()) {
        CapioRemoteFile(_path, *home).close();
    }
}

void CapioFile::commitOnClose() {
    setCommitted();
    if (!remoteHome()) {
        dump();
    }
}

void CapioFile::commitOnTermination() {
    setCommitted();
    if (const auto home = remoteHome()) {
        CapioRemoteFile(_path, *home).publishCommit();
    } else {
        dump();
    }
}

bool CapioFile::isCommitted() const {
    START_LOG(gettid(), "capio_file is complete? %s", this->_committed ? "true" : "false");
    std::lock_guard lg(_mutex);
    return this->_committed;
}

void CapioFile::waitForData(const long offset) const {
    START_LOG(gettid(), "call()");
    LOG("Thread waiting for data to be available");
    Waiter waiter(*this);
    waiter.waitForData(offset);
}

void CapioFile::setCommitted(const bool commit) {
    START_LOG(gettid(), "setting capio_file._complete=%s", commit ? "true" : "false");
    std::lock_guard lg(_mutex);
    if (this->_committed != commit) {
        this->_committed = commit;
        if (this->_committed) {
            _committed_cv.notify_all();
            _data_avail_cv.notify_all();
        }
    }
}

void CapioFile::addFd(int tid, int fd) {
    START_LOG(gettid(), "call(tid=%d, fd=%d)", tid, fd);
    std::lock_guard lg(_mutex_threads_fd);
    _threads_fd.emplace_back(tid, fd);
}

void CapioFile::waitForCommit() const {
    START_LOG(gettid(), "call()");
    LOG("Thread waiting for file to be committed");
    Waiter waiter(*this);
    waiter.waitForCommit();
}

void CapioFile::close() {
    START_LOG(gettid(), "call()");
    _commit_tracker.close();
    LOG("AFTER: _n_close=%u / _n_opens=%u", _commit_tracker.closeCount(),
        _commit_tracker.openCount());
}

void CapioFile::dump() {
    START_LOG(gettid(), "call()");

    if (_permanent && !_directory && _home_node) {
        const off64_t size = getFileSize();
        if (auto *mapped = std::get_if<MappedBuffer>(&_buffer); mapped && !mapped->commit(size)) {
            ERR_EXIT("ftruncate/close commit capio_file");
        }
    }
}

void CapioFile::createBuffer(const std::filesystem::path &path, const bool home_node) {
    START_LOG(gettid(), "call(path=%s, home_node=%s)", path.c_str(), home_node ? "true" : "false");
    std::lock_guard lock(_mutex);
    if (std::visit([](const auto &buf) { return buf.empty(); }, _buffer)) {
        const std::unique_lock buffer_lock(_mutex_buffer);
        _home_node = home_node;
        if (_permanent && home_node) {
            const auto real_path = fs_root().real(path);
            if (_directory) {
                std::filesystem::create_directory(real_path);
                std::filesystem::permissions(real_path, std::filesystem::perms::owner_all);
                _buffer.emplace<HeapBuffer>().allocate(_requested_size);
            } else {
                LOG("creating mem mapped file");
                // switch the active backing to the mmap-backed buffer and map the real file
                auto &mapped = _buffer.emplace<MappedBuffer>();
                if (!mapped.allocate(real_path, _requested_size)) {
                    ERR_EXIT("mmap %s CapioFile constructor", real_path.c_str());
                }
            }
        } else {
            _buffer.emplace<HeapBuffer>().allocate(_requested_size);
        }
    }
}

void CapioFile::expandBuffer(const off64_t data_size) {
    START_LOG(gettid(), "call(data_size=%lld)", static_cast<long long>(data_size));
    std::lock_guard lock(_mutex);
    _grow(data_size);
}

void CapioFile::_grow(const off64_t data_size) {
    START_LOG(gettid(), "call(data_size=%lld)", static_cast<long long>(data_size));
    const auto sectors = getSectors();
    const std::unique_lock buffer_lock(_mutex_buffer);
    char *const nb = std::visit([&](auto &buf) { return buf.grow(data_size, sectors); }, _buffer);
    if (nb == nullptr) {
        ERR_EXIT("grow buffer of CapioFile to %lld bytes", static_cast<long long>(data_size));
    }
}

char *CapioFile::_data() const {
    return std::visit([](const auto &a) { return a.data(); }, _buffer);
}

off64_t CapioFile::getBufSize() const {
    return std::visit([](const auto &a) { return a.size(); }, _buffer);
}

std::vector<std::pair<int, int>> CapioFile::getFds() const {
    const std::lock_guard lock(_mutex_threads_fd);
    return _threads_fd;
}

off64_t CapioFile::getFileSize() const {
    const shared_lock_guard slg(_mutex_sectors);
    return _sectors.fileSize();
}

off64_t CapioFile::getSectorEnd(off64_t offset) const {
    START_LOG(gettid(), "call(offset=%ld)", offset);

    const shared_lock_guard slg(_mutex_sectors);
    return _sectors.sectorEnd(offset);
}
std::vector<std::pair<off64_t, off64_t>> CapioFile::getSectors() const {
    const shared_lock_guard slg(_mutex_sectors);
    return _sectors.sectors();
}

off64_t CapioFile::getStoredSize() const {
    std::lock_guard lock(_mutex);
    return this->_getStoredSize();
}

void CapioFile::_insertSector(off64_t new_start, off64_t new_end) {
    START_LOG(gettid(), "call(new_start=%ld, new_end=%ld)", new_start, new_end);
    std::lock_guard lock(_mutex_sectors);
    [[maybe_unused]] const auto sector = _sectors.insert(new_start, new_end);
    LOG("Insert sector <%ld, %ld>", sector.first, sector.second);
}

void CapioFile::insertSector(const off64_t new_start, const off64_t new_end) {
    _insertSector(new_start, new_end);

    // wake threads waiting for new data
    std::lock_guard lock(_mutex);
    _data_avail_cv.notify_all();
}

bool CapioFile::closed() const { return _commit_tracker.closed(); }

bool CapioFile::deletable() const { return _commit_tracker.deletable(); }

bool CapioFile::isDirectory() const { return _directory; }

void CapioFile::open() { _commit_tracker.open(); }

off64_t CapioFile::seekData(off64_t offset) const {
    START_LOG(gettid(), "call(offset=%ld)", offset);
    const shared_lock_guard slg(_mutex_sectors);
    return _sectors.seekData(offset);
}

off64_t CapioFile::seekHole(off64_t offset) const {
    START_LOG(gettid(), "call(offset=%ld)", offset);
    const shared_lock_guard slg(_mutex_sectors);
    return _sectors.seekHole(offset);
}

void CapioFile::removeFd(int tid, int fd) {
    std::lock_guard lock(_mutex_threads_fd);
    if (const auto it = std::find(_threads_fd.begin(), _threads_fd.end(), std::make_pair(tid, fd));
        it != _threads_fd.end()) {
        _threads_fd.erase(it);
    }
}

void CapioFile::_store(const off64_t offset, const off64_t nbytes,
                       const std::function<void(char *dest)> &fill) {
    std::lock_guard lock(_mutex);
    if (nbytes > 0 && offset + nbytes > getBufSize()) {
        _grow(offset + nbytes);
    }
    fill(_data() + offset);
    // Before the lock is released: a buffer that grows keeps only the data of the sectors
    _insertSector(offset, offset + nbytes);
    _data_avail_cv.notify_all();
}

void CapioFile::read(SPSCQueue &queue, const off64_t offset, const off64_t nbytes) {
    START_LOG(gettid(), "call(offset=%ld, nbytes=%ld)", offset, nbytes);
    _store(offset, nbytes, [&](char *dest) { queue.read(dest, nbytes); });
}

void CapioFile::read(const std::string &node, const off64_t offset, const off64_t nbytes) {
    START_LOG(gettid(), "call(node=%s, offset=%ld, nbytes=%ld)", node.c_str(), offset, nbytes);
    _store(offset, nbytes, [&](char *dest) {
        if (nbytes != 0) {
            backend->recv_file(dest, nbytes, node);
        }
    });
}

void CapioFile::read(const CapioFile &src, const off64_t src_offset, const off64_t dst_offset,
                     const off64_t nbytes) {
    START_LOG(gettid(), "call(src_offset=%ld, dst_offset=%ld, nbytes=%ld)", src_offset, dst_offset,
              nbytes);
    if (&src == this) {
        // The source is read after the buffer has grown, and may overlap the destination
        _store(dst_offset, nbytes,
               [&](char *dest) { memmove(dest, _data() + src_offset, nbytes); });
        return;
    }
    std::unique_lock source_lock(src._mutex, std::defer_lock);
    std::unique_lock lock(_mutex, std::defer_lock);
    std::lock(lock, source_lock);
    if (dst_offset + nbytes > getBufSize()) {
        _grow(dst_offset + nbytes);
    }
    memcpy(_data() + dst_offset, src._data() + src_offset, nbytes);
    _insertSector(dst_offset, dst_offset + nbytes);
    _data_avail_cv.notify_all();
}

void CapioFile::read(const std::string_view data, const off64_t offset) {
    _store(offset, static_cast<off64_t>(data.size()),
           [&](char *dest) { memcpy(dest, data.data(), data.size()); });
}

void CapioFile::addDirectoryEntry(linux_dirent64 entry) {
    START_LOG(gettid(), "call(name=%s)", entry.d_name);
    std::lock_guard lock(_mutex);
    const off64_t offset = _getStoredSize();
    const off64_t end    = offset + static_cast<off64_t>(sizeof(entry));
    entry.d_off          = end;
    if (end > getBufSize()) {
        _grow(end);
    }
    memcpy(_data() + offset, &entry, sizeof(entry));
    _insertSector(offset, end);
    _data_avail_cv.notify_all();
}

void CapioFile::copyData(const off64_t offset, char *dest, const off64_t count) const {
    std::lock_guard lock(_mutex);
    if (count > 0) {
        memcpy(dest, _data() + offset, count);
    }
}

std::vector<std::pair<off64_t, std::string>> CapioFile::peekData(const off64_t offset,
                                                                 const off64_t count) const {
    START_LOG(gettid(), "call(offset=%ld, count=%ld)", offset, count);
    // Without _mutex, which _store() holds while it receives data: it writes the bytes of a sector
    // before it records the sector, and the buffer does not move under _mutex_buffer
    const std::shared_lock buffer_lock(_mutex_buffer);
    std::vector<std::pair<off64_t, std::string>> pieces;
    for (const auto &[sector_start, sector_end] : getSectors()) {
        const off64_t start = std::max(offset, sector_start);
        const off64_t end   = std::min({offset + count, sector_end, getBufSize()});
        if (start < end) {
            pieces.emplace_back(start, std::string(_data() + start, end - start));
        }
    }
    return pieces;
}

void CapioFile::useData(const off64_t offset, const off64_t count,
                        const std::function<void(char *data)> &use) const {
    const std::shared_lock buffer_lock(_mutex_buffer);
    use(count == 0 ? nullptr : _data() + offset);
}

off64_t CapioFile::_getStoredSize() const {
    const shared_lock_guard slg(_mutex_sectors);
    return _sectors.fileSize();
}

bool CapioFile::bufferToAllocate() const {
    std::lock_guard lg(_mutex);
    return std::visit([](const auto &buf) { return buf.empty(); }, _buffer);
}

void CapioFile::truncate() {
    {
        const std::lock_guard lock(_mutex);
        const std::lock_guard sectors_lock(_mutex_sectors);
        _sectors.clear();
    }
    _real_file_size = 0;
    markModified();
}

off64_t CapioFile::getRealFileSize() const { return this->_real_file_size; }

void CapioFile::setRealFileSize(const off64_t size) { this->_real_file_size = size; }

bool CapioFile::isFirstWrite() const { return this->_first_write; }

void CapioFile::registerFirstWrite() { this->_first_write = false; }

bool CapioFile::claimFirstWrite() { return this->_first_write.exchange(false); }

bool CapioFile::hasDirectoryEntry(const std::string &name) const {
    START_LOG(gettid(), "call(name=%s)", name.c_str());
    std::lock_guard lock(_mutex);
    const shared_lock_guard sectors_lock(_mutex_sectors);
    const auto end  = _sectors.fileSize();
    char *const buf = _data();
    if (buf == nullptr) {
        return false;
    }
    constexpr off64_t record = sizeof(linux_dirent64);
    for (off64_t offset = 0; offset + record <= end; offset += record) {
        if (name == reinterpret_cast<const linux_dirent64 *>(buf + offset)->d_name) {
            return true;
        }
    }
    return false;
}

void CapioFile::incrementDirectoryFileCount(const unsigned int count) {
    _commit_tracker.incrementDirectoryFileCount(count);
    this->_data_avail_cv.notify_all();
}

bool CapioFile::removeDirectoryEntry(const std::string &name) {
    START_LOG(gettid(), "call(name=%s)", name.c_str());
    std::lock_guard lock(_mutex);
    std::lock_guard sectors_lock(_mutex_sectors);
    const auto end  = _sectors.fileSize();
    char *const buf = _data();
    if (buf == nullptr || end <= 0) {
        return false;
    }
    // The listing is an array of fixed-size records, which getdents hands out by index.
    constexpr off64_t record = sizeof(linux_dirent64);
    for (off64_t offset = 0; offset + record <= end; offset += record) {
        auto *entry = reinterpret_cast<linux_dirent64 *>(buf + offset);
        if (name != entry->d_name) {
            continue;
        }
        std::memmove(buf + offset, buf + offset + record, end - offset - record);
        _sectors.clear();
        if (end - record > 0) {
            _sectors.insert(0, end - record);
        }
        _commit_tracker.decrementDirectoryFileCount();
        LOG("removed entry %s", name.c_str());
        return true;
    }
    return false;
}

unsigned int CapioFile::getCurrentDirectoryFileCount() const {
    return _commit_tracker.directoryFileCount();
}

unsigned int CapioFile::getDirectoryExpectedFileCount() const {
    return _commit_tracker.expectedDirectoryFileCount();
}

// The operations that answer a client with what the file holds. A producer sees the file it
// wrote, so it is served here; for a file held by another server the copy kept here is used when
// it has the data, and the home is asked otherwise.

void CapioFile::serve(const int tid, const int fd, const off64_t count, const bool is_prod) {
    if (!is_prod) {
        if (const auto home = remoteHome()) {
            CapioRemoteFile(_path, *home).serve(*this, tid, fd, count);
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
    // A producer sees the file as it wrote it, even when another server holds it. For any other
    // client only the home knows the type, the size and the attributes: the copy kept here is made
    // as an empty regular file, and a read that commits it brings only data.
    if (!home || client_manager->isProducer(tid, _path)) {
        client_manager->replyToClient(tid, getStat());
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

void CapioFile::storeStat(const struct stat &statbuf) { _metadata.store(statbuf); }

void CapioFile::markModified() { _metadata.markModified(); }

struct stat CapioFile::getStat() const {
    auto statbuf    = _metadata.stat();
    statbuf.st_size = getFileSize();
    return statbuf;
}

void CapioFile::storeAttributes(const mode_t mode, const uid_t uid, const gid_t gid) {
    _metadata.setAttributes(mode, uid, gid);
}

void CapioFile::setAttributes(const mode_t mode, const uid_t uid, const gid_t gid) {
    storeAttributes(mode, uid, gid);
    if (const auto home = remoteHome()) {
        CapioRemoteFile(_path, *home).setAttributes(mode, uid, gid);
    }
}

bool CapioFile::claimCreation(const int tid) {
    if (!claimFirstWrite()) {
        return false;
    }
    // This object may be older than the file: it is made for whoever waits for the file
    _metadata.markCreated();
    if (home_node_service->claimHome(_path)) {
        storage_manager->updateDirectory(tid, _path);
    } else {
        create();
    }
    return true;
}

void CapioFile::unlink(const int tid) {
    if (const auto home = remoteHome()) {
        CapioRemoteFile(_path, *home).unlink(tid);
        return;
    }
    if (deletable()) {
        const std::filesystem::path path = _path; // the removal destroys this file
        storage_manager->remove(path);
        storage_manager->removeFromDirectory(path);
        home_node_service->remove(path);
    }
    if (tid >= 0) {
        client_manager->replyToClient(tid, 0);
    }
}

void CapioFile::rename(const int tid, const std::filesystem::path &newpath) {
    START_LOG(gettid(), "call(tid=%d, oldpath=%s, newpath=%s)", tid, _path.c_str(),
              newpath.c_str());
    if (const auto home = remoteHome()) {
        CapioRemoteFile(_path, *home).rename(tid, newpath);
        return;
    }
    const std::filesystem::path oldpath = _path; // the rename changes the path of this file
    if (newpath.empty()) {
        storage_manager->rename(oldpath, StorageManager::namelessKey());
        if (tid < 0) {
            client_manager->forgetProducedFiles(oldpath);
        } else {
            client_manager->removeProducedFile(tid, oldpath);
        }
        storage_manager->removeFromDirectory(oldpath);
        home_node_service->remove(oldpath);
    } else if (oldpath != newpath) { // else it must not be dropped as the file it replaces
        if (const auto replaced = storage_manager->resolve(newpath, false)) {
            replaced->get().dropAsReplaced();
        }
        storage_manager->rename(oldpath, newpath);
        // The renaming process produced the file it renames: commit it under its new name
        if (tid < 0) {
            client_manager->renameProducedFiles(oldpath, newpath);
        } else if (const auto &produced = client_manager->getProducedFiles(tid);
                   produced.find(oldpath) != produced.end()) {
            client_manager->removeProducedFile(tid, oldpath);
            client_manager->registerProducedFile(tid, newpath);
        }
        // Drop the old name from its directory: updateDirectory appends newpath's entry without
        // checking for one already there.
        storage_manager->removeFromDirectory(oldpath);
        if (storage_manager->tryGet(get_parent_dir_path(newpath))) {
            storage_manager->updateDirectory(tid, newpath);
        }
        home_node_service->rename(oldpath, newpath);
    }
    if (tid >= 0) {
        client_manager->replyToClient(tid, 0);
    }
}

void CapioFile::finishRename(const int tid, const long result,
                             const std::filesystem::path &newpath) {
    const std::filesystem::path oldpath = _path; // the rename changes the path of this file
    if (result == 0 && !newpath.empty()) {
        client_manager->renameProducedFiles(oldpath, newpath);
        if (!storage_manager->tryGet(newpath)) {
            storage_manager->rename(oldpath, newpath);
        }
    }
    client_manager->replyToClient(tid, result);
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
