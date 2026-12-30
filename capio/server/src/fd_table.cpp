/**
 * @file fd_table.cpp
 * @brief Implementation of FdTable for StorageManager.
 */

#include "storage/fd/table.hpp"

#include "calf/StlLogger.h"

#include "storage/file/file.hpp"
#include "utils/shared_mutex.hpp"

CapioFile &FdTable::_get(const pid_t pid, const int fd) const {
    START_LOG(gettid(), "call(pid=%d, fd=%d)", pid, fd);
    if (_opened_fd_map[pid].find(fd) == _opened_fd_map[pid].end()) {
        ERR_EXIT("File descriptor %d is not opened for process with tid %d", fd, pid);
    }
    return *_opened_fd_map[pid][fd]._pointer;
}

const std::filesystem::path &FdTable::_getPath(const pid_t tid, const int fd) const {
    static const std::filesystem::path unknown;
    // Not operator[]: it would add a descriptor that the client does not have
    const auto client = _opened_fd_map.find(tid);
    if (client == _opened_fd_map.end()) {
        return unknown;
    }
    const auto descriptor = client->second.find(fd);
    return descriptor == client->second.end() ? unknown : descriptor->second._path;
}

std::vector<int> FdTable::_getFileDescriptors(const pid_t tid) const {
    std::vector<int> fds;
    for (const auto &[file_descriptor, _] : _opened_fd_map[tid]) {
        fds.push_back(file_descriptor);
    }
    return fds;
}

std::unordered_map<pid_t, std::vector<int>> FdTable::_getFileDescriptors() const {
    std::unordered_map<pid_t, std::vector<int>> tid_fd_pairs;
    for (auto &[thread_id, opened_files] : _opened_fd_map) {
        for (auto &[file_descriptor, _] : opened_files) {
            tid_fd_pairs[thread_id].push_back(file_descriptor);
        }
    }
    return tid_fd_pairs;
}

off64_t FdTable::_setFileOffset(const pid_t tid, const int fd, const off64_t offset) const {
    return *_opened_fd_map[tid][fd]._offset = offset;
}

off64_t FdTable::_getFileOffset(const int tid, const int fd) const {
    return *_opened_fd_map[tid][fd]._offset;
}

void FdTable::_rename(const std::filesystem::path &oldpath, const std::filesystem::path &newpath) {
    for (auto &[thread_id, opened_files] : _opened_fd_map) {
        for (auto &[file_descriptor, capio_file_repr] : opened_files) {
            if (capio_file_repr._path == oldpath) {
                capio_file_repr._path = newpath;
            }
        }
    }
}

void FdTable::_dup(const pid_t tid, const int old_fd, const int new_fd) {
    _opened_fd_map[tid][new_fd]._path    = _opened_fd_map[tid][old_fd]._path;
    _opened_fd_map[tid][new_fd]._pointer = _opened_fd_map[tid][old_fd]._pointer;
    _opened_fd_map[tid][new_fd]._offset  = _opened_fd_map[tid][old_fd]._offset;

    _opened_fd_map[tid][new_fd]._pointer->open();
    _opened_fd_map[tid][new_fd]._pointer->addFd(tid, new_fd);
}

void FdTable::_removeFromTid(const pid_t tid, const int fd) {
    START_LOG(gettid(), "call(tid=%d, fd=%d)", tid, fd);
    if (_opened_fd_map[tid][fd]._path.empty()) {
        LOG("PATH is empty. returning");
        return;
    }

    _opened_fd_map[tid][fd]._pointer->removeFd(tid, fd);
    _opened_fd_map[tid].erase(fd);
}

void FdTable::_add(const pid_t tid, const int fd, const std::filesystem::path &path,
                   CapioFile *file, const off64_t offset) {
    _opened_fd_map[tid][fd]._path    = path;
    _opened_fd_map[tid][fd]._pointer = file;
    _opened_fd_map[tid][fd]._offset  = std::make_shared<off64_t>(offset);
}

std::unique_lock<std::shared_mutex> FdTable::lockExclusive() {
    return std::unique_lock<std::shared_mutex>(_mutex);
}

CapioFile &FdTable::get(const pid_t pid, const int fd) const {
    START_LOG(gettid(), "call(pid=%d, fd=%d)", pid, fd);
    const shared_lock_guard slg(_mutex);
    return _get(pid, fd);
}

const std::filesystem::path &FdTable::getPath(const pid_t tid, const int fd) const {
    const shared_lock_guard slg(_mutex);
    return _getPath(tid, fd);
}

std::vector<int> FdTable::getFileDescriptors(const pid_t tid) const {
    const shared_lock_guard slg(_mutex);
    return _getFileDescriptors(tid);
}

std::unordered_map<pid_t, std::vector<int>> FdTable::getFileDescriptors() const {
    const shared_lock_guard slg(_mutex);
    return _getFileDescriptors();
}

off64_t FdTable::setFileOffset(const pid_t tid, const int fd, const off64_t offset) const {
    START_LOG(gettid(), "call(tid=%d, fd=%d, offset=%ld)", tid, fd, offset);
    const std::unique_lock lock(_mutex);
    return _setFileOffset(tid, fd, offset);
}

off64_t FdTable::getFileOffset(const int tid, const int fd) const {
    const shared_lock_guard slg(_mutex);
    return _getFileOffset(tid, fd);
}

void FdTable::add(const pid_t tid, const int fd, const std::filesystem::path &path, CapioFile &file,
                  const off64_t offset) {
    const std::unique_lock lock(_mutex);
    _add(tid, fd, path, &file, offset);
}

void FdTable::dup(const pid_t tid, const int old_fd, const int new_fd) {
    START_LOG(gettid(), "call(old_fd=%d, new_fd=%d)", old_fd, new_fd);
    const std::unique_lock lock(_mutex);
    _dup(tid, old_fd, new_fd);
}

void FdTable::removeFromTid(const pid_t tid, const int fd) {
    START_LOG(gettid(), "call(tid=%d, fd=%d)", tid, fd);
    const std::unique_lock lock(_mutex);
    _removeFromTid(tid, fd);
}
