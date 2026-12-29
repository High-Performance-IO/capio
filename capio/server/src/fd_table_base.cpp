#include "storage/fd_table_base.hpp"

#include <iterator>

#include "common/path.hpp"

const std::filesystem::path &FdTableBase::_path(const pid_t pid, const int fd) const {
    static const std::filesystem::path unknown;
    const auto process = _opened_fd_map.find(pid);
    if (process == _opened_fd_map.end()) {
        return unknown;
    }
    const auto descriptor = process->second.find(fd);
    return descriptor == process->second.end() ? unknown : descriptor->second;
}

std::filesystem::path &FdTableBase::_pathForUpdate(const pid_t pid, const int fd) const {
    return _opened_fd_map[pid][fd];
}

void FdTableBase::_addPath(const pid_t pid, const int fd, const std::filesystem::path &path) {
    _opened_fd_map[pid][fd] = path;
}

void FdTableBase::_dupPath(const pid_t pid, const int old_fd, const int new_fd) {
    if (old_fd == new_fd) {
        return;
    }
    const auto old_path = _path(pid, old_fd);
    if (!old_path.empty()) {
        _opened_fd_map[pid][new_fd] = old_path;
    }
}

void FdTableBase::_erasePath(const pid_t pid, const int fd) {
    const auto process = _opened_fd_map.find(pid);
    if (process != _opened_fd_map.end()) {
        process->second.erase(fd);
    }
}

std::optional<std::filesystem::path> FdTableBase::_removePath(const pid_t pid, const int fd) {
    const auto process = _opened_fd_map.find(pid);
    if (process == _opened_fd_map.end()) {
        return std::nullopt;
    }
    const auto descriptor = process->second.find(fd);
    if (descriptor == process->second.end()) {
        return std::nullopt;
    }
    const std::filesystem::path removed = descriptor->second;
    process->second.erase(descriptor);
    if (process->second.empty()) {
        _opened_fd_map.erase(process);
    }
    return removed;
}

bool FdTableBase::_owns(const pid_t pid, const int fd) const {
    const auto process = _opened_fd_map.find(pid);
    return process != _opened_fd_map.end() && process->second.count(fd) != 0;
}

bool FdTableBase::_hasProcess(const pid_t pid) const { return _opened_fd_map.count(pid) != 0; }

std::vector<int> FdTableBase::_fileDescriptors(const pid_t pid) const {
    std::vector<int> fds;
    for (const auto &descriptor : _opened_fd_map[pid]) {
        fds.push_back(descriptor.first);
    }
    return fds;
}

std::unordered_map<pid_t, std::vector<int>> FdTableBase::_fileDescriptors() const {
    std::unordered_map<pid_t, std::vector<int>> tid_fd_pairs;
    for (const auto &process : _opened_fd_map) {
        for (const auto &descriptor : process.second) {
            tid_fd_pairs[process.first].push_back(descriptor.first);
        }
    }
    return tid_fd_pairs;
}

void FdTableBase::_renamePath(const std::filesystem::path &oldpath,
                              const std::filesystem::path &newpath) {
    for (auto &process : _opened_fd_map) {
        for (auto &descriptor : process.second) {
            if (descriptor.second == oldpath) {
                descriptor.second = newpath;
            }
        }
    }
}

void FdTableBase::_forgetAtOrBelow(const std::string &path) {
    for (auto &process : _opened_fd_map) {
        for (auto descriptor = process.second.begin(); descriptor != process.second.end();) {
            descriptor = is_at_or_below(descriptor->second.string(), path)
                             ? process.second.erase(descriptor)
                             : std::next(descriptor);
        }
    }
}

void FdTableBase::_moveAtOrBelow(const std::string &from, const std::string &to) {
    for (auto &process : _opened_fd_map) {
        for (auto &descriptor : process.second) {
            const std::string current = descriptor.second.string();
            if (is_at_or_below(current, from)) {
                descriptor.second = to + current.substr(from.size());
            }
        }
    }
}
