/**
 * @file file_descriptor_table.cpp
 * @brief Implementation of `FileDescriptorTable` and fork protection.
 */
#include "utils/file_descriptor_table.hpp"

#include <new>
#include <pthread.h>
#include <stdexcept>

#include "common/constants.hpp"
#include "common/path.hpp"
#include "common/platform.hpp"
#include "utils/file_descriptor_snapshot.hpp"
#include "utils/kernel.hpp"

FileDescriptorTable::FileDescriptorTable(const long tid) {
    FileDescriptorSnapshot::read(*this, tid);
}

void FileDescriptorTable::createSnapshot(const long tid) const {
    FileDescriptorSnapshot::write(*this, tid);
}

void FileDescriptorTable::_remove(const int fd) {
    const auto descriptor = _descriptors.find(fd);
    if (descriptor == _descriptors.end()) {
        return;
    }
    if (const auto file = std::dynamic_pointer_cast<FileObject>(descriptor->second)) {
        if (const auto path = _paths.find(file->path()); path != _paths.end()) {
            path->second.erase(fd);
        }
    }
    _descriptors.erase(descriptor);
}

std::shared_ptr<FileObject> FileDescriptorTable::_file(const int fd) const {
    // The one place that turns an object into a file for the getters (see DescriptorObject)
    const auto file = std::dynamic_pointer_cast<FileObject>(_descriptors.at(fd));
    if (file == nullptr) {
        throw std::out_of_range("the descriptor is not a file");
    }
    return file;
}

std::shared_mutex &FileDescriptorTable::mutex() {
    // Made at its first use: the table is used before the constructors of the library have run
    static std::shared_mutex mutex;
    return mutex;
}

void FileDescriptorTable::protectAcrossFork() {
    // The lock is held during the fork, so that the child gets a whole table. The child cannot
    // unlock it: the lock knows its owner by thread id, which the child has a new one of. So the
    // child gets a new lock, in the place of the old one.
    pthread_atfork([] { mutex().lock(); }, [] { mutex().unlock(); },
                   [] {
                       new (&mutex()) std::shared_mutex();
                       // The threads that held the locks of the objects are gone
                       if (fd_table != nullptr) {
                           fd_table->afterFork();
                       }
                   });
}

void FileDescriptorTable::addPath(const std::string &path) {
    const std::lock_guard lock(mutex());
    _paths.try_emplace(path);
}

void FileDescriptorTable::add(const int fd, const std::string &path, const off64_t offset,
                              const off64_t size, const int flags, const bool cloexec) {
    const std::lock_guard lock(mutex());
    _remove(fd);
    _paths[path].insert(fd);
    auto file = std::make_shared<FileObject>(path, offset, size, flags, cloexec);
    file->setFd(fd);
    _descriptors.insert_or_assign(fd, std::move(file));
}

void FileDescriptorTable::addObject(const int fd, std::shared_ptr<DescriptorObject> object,
                                    const bool cloexec) {
    const std::lock_guard lock(mutex());
    _remove(fd);
    object->setFd(fd);
    object->setCloexec(cloexec);
    _descriptors.insert_or_assign(fd, std::move(object));
}

std::shared_ptr<DescriptorObject> FileDescriptorTable::object(const int fd) const {
    const std::shared_lock lock(mutex());
    const auto found = _descriptors.find(fd);
    return found == _descriptors.end() ? nullptr : found->second;
}

bool FileDescriptorTable::isFile(const int fd) const {
    return std::dynamic_pointer_cast<FileObject>(object(fd)) != nullptr;
}

void FileDescriptorTable::afterFork() {
    for (const auto &[fd, descriptor] : _descriptors) {
        descriptor->afterFork();
    }
}

void FileDescriptorTable::dup(const int old_fd, const int new_fd, const bool cloexec) {
    const std::lock_guard lock(mutex());
    auto copy = _descriptors.at(old_fd)->duplicate();
    copy->setFd(new_fd);
    copy->setCloexec(cloexec);
    _remove(new_fd);
    if (const auto file = std::dynamic_pointer_cast<FileObject>(copy)) {
        _paths[file->path()].insert(new_fd);
    }
    _descriptors.insert_or_assign(new_fd, std::move(copy));
}

void FileDescriptorTable::remove(const int fd) {
    const std::lock_guard lock(mutex());
    _remove(fd);
}

long FileDescriptorTable::close(const int fd, const std::function<void(long result)> &announce) {
    const std::lock_guard lock(mutex());
    _remove(fd);
    const long result = Kernel::close(fd);
    if (announce) {
        announce(result);
    }
    return result;
}

long FileDescriptorTable::closeRange(const unsigned first, const unsigned last,
                                     const unsigned flags,
                                     const std::function<void(int fd)> &announce) {
    const std::lock_guard lock(mutex());
    const long result = Kernel::closeRange(first, last, flags);
    if (result < 0) {
        return result;
    }
    std::vector<int> in_range;
    for (const auto &[fd, descriptor] : _descriptors) {
        if (static_cast<unsigned>(fd) >= first && static_cast<unsigned>(fd) <= last) {
            in_range.push_back(fd);
        }
    }
    for (const int fd : in_range) {
        if ((flags & CLOSE_RANGE_CLOEXEC) != 0) {
            _descriptors.at(fd)->setCloexec(true);
        } else {
            _remove(fd);
            if (announce) {
                announce(fd);
            }
        }
    }
    return result;
}

void FileDescriptorTable::removePath(const std::string &path) {
    const std::lock_guard lock(mutex());
    for (auto entry = _paths.begin(); entry != _paths.end();) {
        if (!is_at_or_below(entry->first, path)) {
            ++entry;
            continue;
        }
        for (const int fd : entry->second) {
            _descriptors.erase(fd);
        }
        entry = _paths.erase(entry);
    }
}

void FileDescriptorTable::renamePath(const std::string &old_path, const std::string &new_path) {
    const std::lock_guard lock(mutex());
    std::vector<std::string> moving;
    for (const auto &[path, fds] : _paths) {
        if (is_at_or_below(path, old_path)) {
            moving.push_back(path);
        }
    }
    for (const auto &path : moving) {
        auto entry  = _paths.extract(path);
        entry.key() = new_path + path.substr(old_path.size());
        for (const int fd : entry.mapped()) {
            _file(fd)->setPath(entry.key());
        }
        // If the new name already has open descriptors (a rename over an open file), keep both
        // sets under the new name
        if (auto inserted = _paths.insert(std::move(entry)); !inserted.inserted) {
            inserted.position->second.merge(inserted.node.mapped());
        }
    }
}

bool FileDescriptorTable::contains(const int fd) const {
    const std::shared_lock lock(mutex());
    return _descriptors.find(fd) != _descriptors.end();
}

bool FileDescriptorTable::containsPath(const std::string &path) const {
    const std::shared_lock lock(mutex());
    return _paths.find(path) != _paths.end();
}

std::vector<int> FileDescriptorTable::fds() const {
    const std::shared_lock lock(mutex());
    std::vector<int> fds;
    fds.reserve(_descriptors.size());
    for (const auto &[fd, _] : _descriptors) {
        fds.push_back(fd);
    }
    return fds;
}

std::string FileDescriptorTable::path(const int fd) const {
    const std::shared_lock lock(mutex());
    return _file(fd)->path();
}

std::optional<std::string> FileDescriptorTable::findPath(const int fd) const {
    const std::shared_lock lock(mutex());
    const auto found = _descriptors.find(fd);
    if (found == _descriptors.end()) {
        return std::nullopt;
    }
    const auto file = std::dynamic_pointer_cast<FileObject>(found->second);
    return file == nullptr ? std::nullopt : std::optional{file->path()};
}

off64_t FileDescriptorTable::offset(const int fd) const {
    const std::shared_lock lock(mutex());
    return _file(fd)->offset();
}

void FileDescriptorTable::setOffset(const int fd, const off64_t offset) {
    const std::lock_guard lock(mutex());
    _file(fd)->setOffset(offset);
}

bool FileDescriptorTable::sharesOffset(const int fd, const int other) const {
    const std::shared_lock lock(mutex());
    return _file(fd)->offsetAddress() == _file(other)->offsetAddress();
}

off64_t FileDescriptorTable::size(const int fd) const {
    const std::shared_lock lock(mutex());
    return _file(fd)->size();
}

int FileDescriptorTable::flags(const int fd) const {
    const std::shared_lock lock(mutex());
    return _descriptors.at(fd)->flags();
}

void FileDescriptorTable::setFlags(const int fd, const int flags) {
    const std::lock_guard lock(mutex());
    _descriptors.at(fd)->setFlags(flags);
}

bool FileDescriptorTable::cloexec(const int fd) const {
    const std::shared_lock lock(mutex());
    return _descriptors.at(fd)->cloexec();
}

void FileDescriptorTable::setCloexec(const int fd, const bool cloexec) {
    const std::lock_guard lock(mutex());
    _descriptors.at(fd)->setCloexec(cloexec);
}
