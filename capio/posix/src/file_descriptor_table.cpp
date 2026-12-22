#include "utils/file_descriptor_table.hpp"

#include <algorithm>
#include <cstring>
#include <new>
#include <stdexcept>

#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include <libsyscall_intercept_hook_point.h>
#include <sys/syscall.h>

#include "common/constants.hpp"
#include "common/path.hpp"

FileObject::FileObject(std::string path, const off64_t offset, const off64_t size, const int flags,
                       const bool cloexec)
    : DescriptorObject(flags, cloexec), _path(std::move(path)),
      _offset(std::make_shared<off64_t>(offset)), _size(size) {}

std::shared_ptr<DescriptorObject> FileObject::duplicate() {
    // The copy constructor is private: make_shared cannot reach it
    return std::shared_ptr<FileObject>(new FileObject(*this));
}

std::string FileDescriptorTable::snapshotPath(const long tid) {
    return SHM_SNAPSHOT_PREFIX + std::to_string(tid);
}

size_t FileDescriptorTable::snapshotLength(const size_t count) {
    return sizeof(SnapshotHeader) + count * sizeof(SnapshotEntry);
}

void *FileDescriptorTable::mapSnapshot(const long fd, const size_t length, const int protection) {
    const long address =
        syscall_no_intercept(SYS_mmap, nullptr, length, protection, MAP_SHARED, fd, 0);
    // An address of user space is never negative: a negative result is -errno
    return address < 0 ? nullptr : reinterpret_cast<void *>(address);
}

void FileDescriptorTable::removeSnapshot(const std::string &path) {
    syscall_no_intercept(SYS_unlinkat, AT_FDCWD, path.c_str(), 0);
}

FileDescriptorTable::FileDescriptorTable(const long tid) {
    const auto path = snapshotPath(tid);
    const long file =
        syscall_no_intercept(SYS_openat, AT_FDCWD, path.c_str(), O_RDONLY | O_CLOEXEC);
    if (file < 0) {
        return;
    }
    removeSnapshot(path); // read once: a later exec writes its own
    struct stat info{};
    void *memory = nullptr;
    if (syscall_no_intercept(SYS_fstat, file, &info) == 0 &&
        static_cast<size_t>(info.st_size) >= sizeof(SnapshotHeader)) {
        memory = mapSnapshot(file, info.st_size, PROT_READ);
    }
    syscall_no_intercept(SYS_close, file);
    if (memory == nullptr) {
        return;
    }
    const auto *header  = static_cast<const SnapshotHeader *>(memory);
    const auto *entries = reinterpret_cast<const SnapshotEntry *>(header + 1);
    if (snapshotLength(header->count) <= static_cast<size_t>(info.st_size)) {
        std::unordered_map<int, int> restored; // entry index -> its descriptor in the table
        for (size_t i = 0; i < header->count; ++i) {
            const SnapshotEntry &entry = entries[i];
            if (entry.cloexec) {
                _closed_by_exec.push_back(entry.fd);
                continue;
            }
            const auto original = restored.find(entry.copy_of);
            if (original != restored.end()) {
                dup(original->second, entry.fd, false);
            } else {
                add(entry.fd, entry.path, entry.offset, entry.size, entry.flags, false);
                restored.emplace(entry.copy_of, entry.fd);
            }
        }
    }
    syscall_no_intercept(SYS_munmap, memory, info.st_size);
}

void FileDescriptorTable::createSnapshot(const long tid) const {
    const std::shared_lock lock(mutex());
    const auto path  = snapshotPath(tid);
    // The files only: another object is closed by the exec (it is close-on-exec), or is not for
    // CAPIO
    const auto files = static_cast<size_t>(
        std::count_if(_descriptors.begin(), _descriptors.end(), [](const auto &descriptor) {
            return std::dynamic_pointer_cast<FileObject>(descriptor.second) != nullptr;
        }));
    if (files == 0) {
        removeSnapshot(path); // one left by an exec that failed
        return;
    }
    const auto length = snapshotLength(files);
    const long file =
        syscall_no_intercept(SYS_openat, AT_FDCWD, path.c_str(),
                             O_CREAT | O_RDWR | O_TRUNC | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (file < 0) {
        return;
    }
    void *memory = nullptr;
    if (syscall_no_intercept(SYS_ftruncate, file, length) == 0) {
        memory = mapSnapshot(file, length, PROT_READ | PROT_WRITE);
    }
    syscall_no_intercept(SYS_close, file);
    if (memory == nullptr) {
        removeSnapshot(path);
        return;
    }
    auto *header  = static_cast<SnapshotHeader *>(memory);
    auto *entries = reinterpret_cast<SnapshotEntry *>(header + 1);
    header->count = files;
    size_t i      = 0;
    std::unordered_map<const off64_t *, int> first_with_offset;
    for (const auto &[fd, descriptor] : _descriptors) {
        const auto file = std::dynamic_pointer_cast<FileObject>(descriptor);
        if (file == nullptr) {
            continue;
        }
        SnapshotEntry &entry = entries[i];
        entry.fd             = fd;
        entry.copy_of =
            first_with_offset.try_emplace(file->offsetAddress(), static_cast<int>(i)).first->second;
        entry.offset  = file->offset();
        entry.size    = file->size();
        entry.flags   = file->flags();
        entry.cloexec = descriptor->cloexec();
        strncpy(entry.path, file->path().c_str(), PATH_MAX - 1);
        entry.path[PATH_MAX - 1] = '\0';
        ++i;
    }
    syscall_no_intercept(SYS_munmap, memory, length);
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
    const long result = syscall_no_intercept(SYS_close, fd);
    if (announce) {
        announce(result);
    }
    return result;
}

long FileDescriptorTable::closeRange(const unsigned first, const unsigned last,
                                     const unsigned flags,
                                     const std::function<void(int fd)> &announce) {
    const std::lock_guard lock(mutex());
#ifdef SYS_close_range
    const long result = syscall_no_intercept(SYS_close_range, first, last, flags);
#else
    const long result = -ENOSYS;
#endif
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
