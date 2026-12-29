#include "storage/fs_fd_table.hpp"

void FsFdTable::add(const pid_t pid, const int fd, const std::filesystem::path &path) {
    _addPath(pid, fd, path);
}

void FsFdTable::dup(const pid_t pid, const int old_fd, const int new_fd) {
    _dupPath(pid, old_fd, new_fd);
}

std::string FsFdTable::getPath(const pid_t pid, const int fd) const {
    return _path(pid, fd).string();
}

bool FsFdTable::owns(const pid_t pid, const int fd) const { return _owns(pid, fd); }

bool FsFdTable::hasProcess(const pid_t pid) const { return _hasProcess(pid); }

std::optional<std::filesystem::path> FsFdTable::remove(const pid_t pid, const int fd) {
    return _removePath(pid, fd);
}

void FsFdTable::forgetAtOrBelow(const std::string &path) { _forgetAtOrBelow(path); }

void FsFdTable::moveAtOrBelow(const std::string &from, const std::string &to) {
    _moveAtOrBelow(from, to);
}
