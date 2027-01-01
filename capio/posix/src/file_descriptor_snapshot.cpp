/**
 * @file file_descriptor_snapshot.cpp
 * @brief Exec snapshot serialization and `/dev/shm` I/O for `FileDescriptorTable`.
 */
#include "utils/file_descriptor_snapshot.hpp"

#include <algorithm>
#include <cstring>
#include <shared_mutex>
#include <unordered_map>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include "common/platform.hpp"
#include "utils/file_descriptor_table.hpp"
#include "utils/kernel.hpp"

std::string FileDescriptorSnapshot::snapshotPath(const long tid) {
    return Platform::shmDir() + "/capio_snapshot_" + std::to_string(tid);
}

size_t FileDescriptorSnapshot::snapshotLength(const size_t count) {
    return sizeof(SnapshotHeader) + count * sizeof(SnapshotEntry);
}

void *FileDescriptorSnapshot::mapSnapshot(const long fd, const size_t length,
                                          const int protection) {
    const long address = Kernel::mmap(nullptr, length, protection, MAP_SHARED, fd, 0);
    // An address of user space is never negative: a negative result is -errno
    return address < 0 ? nullptr : reinterpret_cast<void *>(address);
}

void FileDescriptorSnapshot::removeSnapshot(const std::string &path) {
    Kernel::unlinkAt(AT_FDCWD, path.c_str(), 0);
}

void FileDescriptorSnapshot::read(FileDescriptorTable &table, const long tid) {
    const auto path = snapshotPath(tid);
    const long file = Kernel::openAt(AT_FDCWD, path.c_str(), O_RDONLY | O_CLOEXEC);
    if (file < 0) {
        return;
    }
    removeSnapshot(path); // read once: a later exec writes its own
    struct stat info{};
    void *memory = nullptr;
    if (Kernel::fstat(file, &info) == 0 &&
        static_cast<size_t>(info.st_size) >= sizeof(SnapshotHeader)) {
        memory = mapSnapshot(file, info.st_size, PROT_READ);
    }
    Kernel::close(file);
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
                table._closed_by_exec.push_back(entry.fd);
                continue;
            }
            const auto original = restored.find(entry.copy_of);
            if (original != restored.end()) {
                table.dup(original->second, entry.fd, false);
            } else {
                table.add(entry.fd, entry.path, entry.offset, entry.size, entry.flags, false);
                restored.emplace(entry.copy_of, entry.fd);
            }
        }
    }
    Kernel::munmap(memory, info.st_size);
}

void FileDescriptorSnapshot::write(const FileDescriptorTable &table, const long tid) {
    const std::shared_lock lock(FileDescriptorTable::mutex());
    const auto path  = snapshotPath(tid);
    // The files only: another object is closed by the exec (it is close-on-exec), or is not for
    // CAPIO
    const auto files = static_cast<size_t>(std::count_if(
        table._descriptors.begin(), table._descriptors.end(), [](const auto &descriptor) {
            return std::dynamic_pointer_cast<FileObject>(descriptor.second) != nullptr;
        }));
    if (files == 0) {
        removeSnapshot(path); // one left by an exec that failed
        return;
    }
    const auto length = snapshotLength(files);
    const long file = Kernel::openAt(AT_FDCWD, path.c_str(), O_CREAT | O_RDWR | O_TRUNC | O_CLOEXEC,
                                     S_IRUSR | S_IWUSR);
    if (file < 0) {
        return;
    }
    void *memory = nullptr;
    if (Kernel::ftruncate(file, length) == 0) {
        memory = mapSnapshot(file, length, PROT_READ | PROT_WRITE);
    }
    Kernel::close(file);
    if (memory == nullptr) {
        removeSnapshot(path);
        return;
    }
    auto *header  = static_cast<SnapshotHeader *>(memory);
    auto *entries = reinterpret_cast<SnapshotEntry *>(header + 1);
    header->count = files;
    size_t i      = 0;
    std::unordered_map<const off64_t *, int> first_with_offset;
    for (const auto &[fd, descriptor] : table._descriptors) {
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
    Kernel::munmap(memory, length);
}
