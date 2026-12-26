#include "server/include/storage/capio_file.hpp"

#include <cstring>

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

bool CapioFile::compareSectors::operator()(const std::pair<off64_t, off64_t> &lhs,
                                           const std::pair<off64_t, off64_t> &rhs) const {
    return (lhs.first < rhs.first);
}

CapioFile::CapioFile() = default;

CapioFile::CapioFile(const bool directory, const unsigned int n_files_expected,
                     const bool permanent, const off64_t init_size,
                     const unsigned int n_close_expected)
    : _requested_size(init_size), _n_files_expected(n_files_expected + 2),
      _n_close_expected(n_close_expected), _directory(directory), _permanent(permanent) {}

CapioFile::CapioFile(const bool directory, const bool permanent, const off64_t init_size,
                     const unsigned int n_close_expected)
    : _requested_size(init_size), _n_close_expected(n_close_expected), _directory(directory),
      _permanent(permanent) {}

CapioFile::~CapioFile() {
    START_LOG(capio_tid(), "call()");
    LOG("Deleting capio_file");
    std::unique_lock lock(_mutex);
    _removed = true;
    _committed_cv.notify_all();
    _data_avail_cv.notify_all();
    _no_waiters_cv.wait(lock, [this] { return _waiters == 0; });
}

CapioFile::Waiter::Waiter(const CapioFile &file) : _file(file) {
    const std::lock_guard lock(_file._mutex);
    ++_file._waiters;
}

CapioFile::Waiter::~Waiter() {
    const std::lock_guard lock(_file._mutex); // held to notify: the file may be destroyed after it
    --_file._waiters;
    _file._no_waiters_cv.notify_all();
}

void CapioFile::Waiter::waitForCommit() const {
    std::unique_lock lock(_file._mutex);
    _file._committed_cv.wait(lock, [this] { return _file._committed || _file._removed; });
}

void CapioFile::Waiter::waitForData(const off64_t offset) const {
    std::unique_lock lock(_file._mutex);
    _file._data_avail_cv.wait(lock, [this, offset] {
        return _file._getStoredSize() >= offset || _file._committed || _file._removed;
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
    START_LOG(capio_tid(), "capio_file is complete? %s", this->_committed ? "true" : "false");
    std::lock_guard lg(_mutex);
    return this->_committed;
}

void CapioFile::waitForData(long offset) const {
    START_LOG(capio_tid(), "call()");
    LOG("Thread waiting for data to be available");
    std::unique_lock lock(_mutex);
    _data_avail_cv.wait(lock,
                        [offset, this] { return this->_getStoredSize() >= offset || _committed; });
}

void CapioFile::setCommitted(const bool commit) {
    START_LOG(capio_tid(), "setting capio_file._complete=%s", commit ? "true" : "false");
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
    START_LOG(capio_tid(), "call(tid=%d, fd=%d)", tid, fd);
    std::lock_guard lg(_mutex_threads_fd);
    _threads_fd.emplace_back(tid, fd);
}

void CapioFile::waitForCommit() const {
    START_LOG(capio_tid(), "call()");
    LOG("Thread waiting for file to be committed");
    std::unique_lock lock(_mutex);
    _committed_cv.wait(lock, [this] { return _committed.load(); });
}

namespace {
/// @brief Decrement @p counter if it is above 0: these counters never go below zero
void decrement_if_positive(std::atomic<unsigned int> &counter) {
    unsigned int value = counter.load();
    while (value > 0 && !counter.compare_exchange_weak(value, value - 1)) {
    }
}
} // namespace

void CapioFile::close() {
    START_LOG(capio_tid(), "call()");
    ++_n_close;
    // A descriptor inherited by a clone is closed without having been counted as an open
    decrement_if_positive(_n_opens);
    LOG("AFTER: _n_close=%u / _n_opens=%u", _n_close.load(), _n_opens.load());
}

void CapioFile::dump() {
    START_LOG(capio_tid(), "call()");

    if (_permanent && !_directory && _home_node) {
        const off64_t size = getFileSize();
        if (auto *mapped = std::get_if<MappedBuffer>(&_buffer); mapped && !mapped->commit(size)) {
            ERR_EXIT("ftruncate/close commit capio_file");
        }
    }
}

void CapioFile::createBuffer(const std::filesystem::path &path, const bool home_node) {
    START_LOG(capio_tid(), "call(path=%s, home_node=%s)", path.c_str(),
              home_node ? "true" : "false");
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
    START_LOG(capio_tid(), "call(data_size=%lld)", static_cast<long long>(data_size));
    std::lock_guard lock(_mutex);
    _grow(data_size);
}

void CapioFile::_grow(const off64_t data_size) {
    START_LOG(capio_tid(), "call(data_size=%lld)", static_cast<long long>(data_size));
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
    if (!_sectors.empty()) {
        return _sectors.rbegin()->second;
    } else {
        return 0;
    }
}

off64_t CapioFile::getSectorEnd(off64_t offset) const {
    START_LOG(capio_tid(), "call(offset=%ld)", offset);

    const shared_lock_guard slg(_mutex_sectors);

    if (_sectors.empty()) {
        return CAPIO_SECTOR_NOT_FOUND;
    }

    if (auto it = _sectors.upper_bound(std::make_pair(offset, 0)); it != _sectors.begin()) {
        --it;
        if (offset <= it->second) {
            return it->second;
        }
    }

    return CAPIO_SECTOR_NOT_FOUND;
}
std::vector<std::pair<off64_t, off64_t>> CapioFile::getSectors() const {
    const shared_lock_guard slg(_mutex_sectors);
    return {_sectors.begin(), _sectors.end()};
}

off64_t CapioFile::getStoredSize() const {
    std::lock_guard lock(_mutex);
    return this->_getStoredSize();
}

void CapioFile::_insertSector(off64_t new_start, off64_t new_end) {
    START_LOG(capio_tid(), "call(new_start=%ld, new_end=%ld)", new_start, new_end);
    std::lock_guard lock(_mutex_sectors);

    // First sector whose start >= new_start
    auto it_start = _sectors.lower_bound({new_start, LLONG_MIN});

    // Check if the previous sector reaches into our range
    if (it_start != _sectors.begin()) {
        if (const auto it_prev = std::prev(it_start); it_prev->second >= new_start) {
            new_start = it_prev->first;
            new_end   = std::max(new_end, it_prev->second);
            it_start  = it_prev;
        }
    }

    // First sector whose start > new_end. Sectors do not include their end, so one that starts
    // at new_end is adjacent, and merged; the comparator only looks at the start
    const auto it_end = _sectors.upper_bound({new_end, LLONG_MIN});

    // Absorb the right edge of the last overlapping sector if needed
    if (it_end != _sectors.begin()) {
        if (const auto it_last = std::prev(it_end); it_last->second > new_end) {
            new_end = it_last->second;
        }
    }

    _sectors.erase(it_start, it_end);
    LOG("Insert sector <%ld, %ld>", new_start, new_end);
    _sectors.emplace(new_start, new_end);
}

void CapioFile::insertSector(const off64_t new_start, const off64_t new_end) {
    _insertSector(new_start, new_end);

    // wake threads waiting for new data
    std::lock_guard lock(_mutex);
    _data_avail_cv.notify_all();
}

bool CapioFile::closed() const { return _n_close_expected == 0 || _n_close == _n_close_expected; }

bool CapioFile::deletable() const { return _n_opens == 0; }

bool CapioFile::isDirectory() const { return _directory; }

void CapioFile::open() { ++_n_opens; }

off64_t CapioFile::seekData(off64_t offset) const {
    START_LOG(capio_tid(), "call(offset=%ld)", offset);
    // As Linux: the first data at or after offset, or -1 (ENXIO) when there is none
    const shared_lock_guard slg(_mutex_sectors);
    if (offset < 0) {
        return -1;
    }
    for (const auto &[start, end] : _sectors) {
        if (offset < end) {
            return std::max(offset, start);
        }
    }
    return -1;
}

off64_t CapioFile::seekHole(off64_t offset) const {
    START_LOG(capio_tid(), "call(offset=%ld)", offset);
    // As Linux: the first hole at or after offset, the end of the file being one, or -1 (ENXIO)
    // at or past the end
    const shared_lock_guard slg(_mutex_sectors);
    if (offset < 0 || _sectors.empty() || offset >= _sectors.rbegin()->second) {
        return -1;
    }
    off64_t hole = offset;
    for (const auto &[start, end] : _sectors) {
        if (start > hole) {
            break;
        }
        hole = std::max(hole, end);
    }
    return hole;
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
    START_LOG(capio_tid(), "call(offset=%ld, nbytes=%ld)", offset, nbytes);
    _store(offset, nbytes, [&](char *dest) { queue.read(dest, nbytes); });
}

void CapioFile::read(const std::string &node, const off64_t offset, const off64_t nbytes) {
    START_LOG(capio_tid(), "call(node=%s, offset=%ld, nbytes=%ld)", node.c_str(), offset, nbytes);
    _store(offset, nbytes, [&](char *dest) {
        if (nbytes != 0) {
            backend->recv_file(dest, nbytes, node);
        }
    });
}

void CapioFile::read(const CapioFile &src, const off64_t src_offset, const off64_t dst_offset,
                     const off64_t nbytes) {
    START_LOG(capio_tid(), "call(src_offset=%ld, dst_offset=%ld, nbytes=%ld)", src_offset,
              dst_offset, nbytes);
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
    START_LOG(capio_tid(), "call(name=%s)", entry.d_name);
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
    START_LOG(capio_tid(), "call(offset=%ld, count=%ld)", offset, count);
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
    const auto it = _sectors.rbegin();
    return (it == _sectors.rend()) ? 0 : it->second;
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
    START_LOG(capio_tid(), "call(name=%s)", name.c_str());
    std::lock_guard lock(_mutex);
    const shared_lock_guard sectors_lock(_mutex_sectors);
    const auto end  = _sectors.empty() ? 0 : _sectors.rbegin()->second;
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
    this->_n_files += count;
    this->_data_avail_cv.notify_all();
}

bool CapioFile::removeDirectoryEntry(const std::string &name) {
    START_LOG(capio_tid(), "call(name=%s)", name.c_str());
    std::lock_guard lock(_mutex);
    std::lock_guard sectors_lock(_mutex_sectors);
    const auto end  = _sectors.empty() ? 0 : _sectors.rbegin()->second;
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
            _sectors.insert({0, end - record});
        }
        decrement_if_positive(_n_files);
        LOG("removed entry %s", name.c_str());
        return true;
    }
    return false;
}

unsigned int CapioFile::getCurrentDirectoryFileCount() const { return this->_n_files; }

unsigned int CapioFile::getDirectoryExpectedFileCount() const { return this->_n_files_expected; }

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

namespace {
timespec now() {
    timespec time{};
    clock_gettime(CLOCK_REALTIME, &time);
    return time;
}
} // namespace

struct stat CapioFile::_newStat(const bool directory) {
    struct stat statbuf{};
    statbuf.st_mode            = directory ? S_IFDIR | 0755 : S_IFREG | 0644;
    statbuf.st_uid             = getuid();
    statbuf.st_gid             = getgid();
    StatTimes::access(statbuf) = StatTimes::modify(statbuf) = StatTimes::change(statbuf) = now();
    return statbuf;
}

void CapioFile::storeStat(const struct stat &statbuf) {
    const std::lock_guard lock(_mutex_stat);
    _stat = statbuf;
}

void CapioFile::markModified() {
    const std::lock_guard lock(_mutex_stat);
    StatTimes::modify(_stat) = StatTimes::change(_stat) = now();
}

struct stat CapioFile::getStat() const {
    struct stat statbuf{};
    {
        const std::lock_guard lock(_mutex_stat);
        statbuf = _stat;
    }
    statbuf.st_size = getFileSize();
    return statbuf;
}

void CapioFile::storeAttributes(const mode_t mode, const uid_t uid, const gid_t gid) {
    const std::lock_guard lock(_mutex_stat);
    StatTimes::change(_stat) = now();
    // mode_t is 16 bits on macOS
    if (mode != static_cast<mode_t>(CAPIO_ATTRIBUTE_UNCHANGED)) {
        _stat.st_mode = (_stat.st_mode & S_IFMT) | (mode & 07777);
    }
    if (uid != CAPIO_ATTRIBUTE_UNCHANGED) {
        _stat.st_uid = uid;
    }
    if (gid != CAPIO_ATTRIBUTE_UNCHANGED) {
        _stat.st_gid = gid;
    }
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
    {
        // This object may be older than the file: it is made for whoever waits for the file
        const std::lock_guard lock(_mutex_stat);
        StatTimes::access(_stat) = StatTimes::modify(_stat) = StatTimes::change(_stat) = now();
    }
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
    START_LOG(capio_tid(), "call(tid=%d, oldpath=%s, newpath=%s)", tid, _path.c_str(),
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
