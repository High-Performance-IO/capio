#include "storage/mem_fd_table.hpp"

#include "calf/StlLogger.h"

#include "storage/capio_file.hpp"
#include "utils/shared_mutex.hpp"

CapioFile &MemFdTable::_get(const pid_t pid, const int fd) const {
    START_LOG(gettid(), "call(pid=%d, fd=%d)", pid, fd);
    if (!_owns(pid, fd)) {
        ERR_EXIT("File descriptor %d is not opened for process with tid %d", fd, pid);
    }
    return *_file_states[pid][fd]._pointer;
}

const std::filesystem::path &MemFdTable::_getPath(const pid_t tid, const int fd) const {
    return _path(tid, fd);
}

std::vector<int> MemFdTable::_getFileDescriptors(const pid_t tid) const {
    _file_states[tid];
    return _fileDescriptors(tid);
}

std::unordered_map<pid_t, std::vector<int>> MemFdTable::_getFileDescriptors() const {
    return _fileDescriptors();
}

off64_t MemFdTable::_setFileOffset(const pid_t tid, const int fd, const off64_t offset) const {
    _pathForUpdate(tid, fd);
    return *_file_states[tid][fd]._offset = offset;
}

off64_t MemFdTable::_getFileOffset(const int tid, const int fd) const {
    _pathForUpdate(tid, fd);
    return *_file_states[tid][fd]._offset;
}

void MemFdTable::_rename(const std::filesystem::path &oldpath,
                         const std::filesystem::path &newpath) {
    _renamePath(oldpath, newpath);
}

void MemFdTable::_dup(const pid_t tid, const int old_fd, const int new_fd) {
    const auto old_path = _pathForUpdate(tid, old_fd);
    const auto pointer  = _file_states[tid][old_fd]._pointer;
    const auto offset   = _file_states[tid][old_fd]._offset;

    _file_states[tid][new_fd]._pointer = pointer;
    _file_states[tid][new_fd]._offset  = offset;
    _addPath(tid, new_fd, old_path);

    pointer->open();
    pointer->addFd(tid, new_fd);
}

void MemFdTable::_removeFromTid(const pid_t tid, const int fd) {
    START_LOG(gettid(), "call(tid=%d, fd=%d)", tid, fd);
    auto &state = _file_states[tid][fd];
    if (_pathForUpdate(tid, fd).empty()) {
        LOG("PATH is empty. returning");
        return;
    }

    state._pointer->removeFd(tid, fd);
    _erasePath(tid, fd);
    _file_states[tid].erase(fd);
}

void MemFdTable::_add(const pid_t tid, const int fd, const std::filesystem::path &path,
                      CapioFile *file, const off64_t offset) {
    _addPath(tid, fd, path);
    _file_states[tid][fd]._pointer = file;
    _file_states[tid][fd]._offset  = std::make_shared<off64_t>(offset);
}

std::unique_lock<std::shared_mutex> MemFdTable::lockExclusive() {
    return std::unique_lock<std::shared_mutex>(_mutex);
}

CapioFile &MemFdTable::get(const pid_t pid, const int fd) const {
    START_LOG(gettid(), "call(pid=%d, fd=%d)", pid, fd);
    const shared_lock_guard slg(_mutex);
    return _get(pid, fd);
}

const std::filesystem::path &MemFdTable::getPath(const pid_t tid, const int fd) const {
    const shared_lock_guard slg(_mutex);
    return _getPath(tid, fd);
}

std::vector<int> MemFdTable::getFileDescriptors(const pid_t tid) const {
    const shared_lock_guard slg(_mutex);
    return _getFileDescriptors(tid);
}

std::unordered_map<pid_t, std::vector<int>> MemFdTable::getFileDescriptors() const {
    const shared_lock_guard slg(_mutex);
    return _getFileDescriptors();
}

off64_t MemFdTable::setFileOffset(const pid_t tid, const int fd, const off64_t offset) const {
    START_LOG(gettid(), "call(tid=%d, fd=%d, offset=%ld)", tid, fd, offset);
    const std::unique_lock lock(_mutex);
    return _setFileOffset(tid, fd, offset);
}

off64_t MemFdTable::getFileOffset(const int tid, const int fd) const {
    const shared_lock_guard slg(_mutex);
    return _getFileOffset(tid, fd);
}

void MemFdTable::add(const pid_t tid, const int fd, const std::filesystem::path &path,
                     CapioFile &file, const off64_t offset) {
    const std::unique_lock lock(_mutex);
    _add(tid, fd, path, &file, offset);
}

void MemFdTable::dup(const pid_t tid, const int old_fd, const int new_fd) {
    START_LOG(gettid(), "call(old_fd=%d, new_fd=%d)", old_fd, new_fd);
    const std::unique_lock lock(_mutex);
    _dup(tid, old_fd, new_fd);
}

void MemFdTable::removeFromTid(const pid_t tid, const int fd) {
    START_LOG(gettid(), "call(tid=%d, fd=%d)", tid, fd);
    const std::unique_lock lock(_mutex);
    _removeFromTid(tid, fd);
}
