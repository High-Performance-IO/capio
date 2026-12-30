/**
 * @file file_metadata.cpp
 * @brief Implementation of FileMetadata.
 */

#include "storage/file/metadata.hpp"

#include <time.h>
#include <unistd.h>

#include "common/constants.hpp"
#include "common/requests.hpp"

FileMetadata::FileMetadata(const bool directory) : _stat(_newStat(directory)) {}

timespec FileMetadata::_now() {
    timespec time{};
    clock_gettime(CLOCK_REALTIME, &time);
    return time;
}

struct stat FileMetadata::_newStat(const bool directory) {
    struct stat statbuf{};
    statbuf.st_mode = directory ? S_IFDIR | 0755 : S_IFREG | 0644;
    statbuf.st_uid  = getuid();
    statbuf.st_gid  = getgid();
    statbuf.st_atim = statbuf.st_mtim = statbuf.st_ctim = _now();
    return statbuf;
}

void FileMetadata::store(const struct stat &statbuf) {
    const std::lock_guard lock(_mutex_stat);
    _stat = statbuf;
}

struct stat FileMetadata::stat() const {
    const std::lock_guard lock(_mutex_stat);
    return _stat;
}

void FileMetadata::markModified() {
    const std::lock_guard lock(_mutex_stat);
    _stat.st_mtim = _stat.st_ctim = _now();
}

void FileMetadata::setAttributes(const mode_t mode, const uid_t uid, const gid_t gid) {
    const std::lock_guard lock(_mutex_stat);
    _stat.st_ctim = _now();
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

void FileMetadata::markCreated() {
    const std::lock_guard lock(_mutex_stat);
    _stat.st_atim = _stat.st_mtim = _stat.st_ctim = _now();
}
