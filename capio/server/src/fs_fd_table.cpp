/**
 * @file fs_fd_table.cpp
 * @brief Implementation of FsFdTable for FsStorageManager.
 */

#include "storage/fd/fs_table.hpp"

#include "utils/filesystem.hpp"

void FsFdTable::add(const pid_t pid, const int fd, const std::filesystem::path &path) {
    _opened_fd_map[pid][fd] = path.string();
}

void FsFdTable::dup(const pid_t pid, const int old_fd, const int new_fd) {
    if (const auto path = getPath(pid, old_fd); !path.empty() && old_fd != new_fd) {
        _opened_fd_map[pid][new_fd] = path;
    }
}

std::string FsFdTable::getPath(const pid_t pid, const int fd) const {
    const auto process = _opened_fd_map.find(pid);
    if (process == _opened_fd_map.end()) {
        return {};
    }
    const auto descriptor = process->second.find(fd);
    return descriptor == process->second.end() ? std::string{} : descriptor->second;
}

bool FsFdTable::owns(const pid_t pid, const int fd) const {
    const auto process = _opened_fd_map.find(pid);
    return process != _opened_fd_map.end() && process->second.count(fd) != 0;
}

bool FsFdTable::hasProcess(const pid_t pid) const { return _opened_fd_map.count(pid) != 0; }

std::optional<std::filesystem::path> FsFdTable::remove(const pid_t pid, const int fd) {
    const auto process = _opened_fd_map.find(pid);
    if (process == _opened_fd_map.end()) {
        return std::nullopt;
    }
    const auto descriptor = process->second.find(fd);
    if (descriptor == process->second.end()) {
        return std::nullopt;
    }
    const std::filesystem::path path = descriptor->second;
    process->second.erase(descriptor);
    if (process->second.empty()) {
        _opened_fd_map.erase(process);
    }
    return path;
}

void FsFdTable::forgetAtOrBelow(const std::string &path) {
    for (auto &[pid, descriptors] : _opened_fd_map) {
        for (auto descriptor = descriptors.begin(); descriptor != descriptors.end();) {
            descriptor = is_at_or_below(descriptor->second, path) ? descriptors.erase(descriptor)
                                                                  : std::next(descriptor);
        }
    }
}

void FsFdTable::moveAtOrBelow(const std::string &from, const std::string &to) {
    for (auto &[pid, descriptors] : _opened_fd_map) {
        for (auto &[fd, path] : descriptors) {
            if (is_at_or_below(path, from)) {
                path = to + path.substr(from.size());
            }
        }
    }
}
