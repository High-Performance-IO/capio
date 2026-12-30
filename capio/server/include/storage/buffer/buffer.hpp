#ifndef CAPIO_SERVER_STORAGE_BUFFER_BUFFER_HPP
#define CAPIO_SERVER_STORAGE_BUFFER_BUFFER_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <sys/mman.h>
#include <sys/types.h> // off64_t
#include <unistd.h>
#include <utility>
#include <vector>

#include "calf/StlLogger.h"
#include "common/platform.hpp"

/// Total allocable bytes for a given requested size, honoring host/cgroup memory limits.
/// Declared before the storage interfaces so their inline methods can use it;
/// defined in storage_allocator.cpp.
off64_t computeAllocableMemQuota(off64_t requested_size);

#include "heap.hpp"
#include "mapped.hpp"

/// @brief Data buffer behind a CapioFile: owns a single buffer pointer/size and its RAII
/// lifecycle, and forwards every storage-specific operation to the strategy template argument.
/// @tparam StorageInterface Strategy holding the per-storage state and logic
/// (HeapStorageInterface or MappedStorageInterface).
template <class StorageInterface> class FileBuffer {
    char *_data   = nullptr;   ///< buffer base, nullptr when not allocated
    off64_t _size = 0;         ///< logical size exposed to the caller
    StorageInterface storage_; ///< storage-specific allocation strategy

  public:
    FileBuffer() = default;
    ~FileBuffer() { release(); }
    FileBuffer(const FileBuffer &)            = delete;
    FileBuffer &operator=(const FileBuffer &) = delete;

    /**
     * @brief Get the buffer base.
     * @return Pointer to the buffer base, or nullptr when not allocated.
     */
    [[nodiscard]] char *data() const { return _data; }

    /**
     * @brief Get the logical size of the buffer.
     * @return The logical size handed to the caller.
     */
    [[nodiscard]] off64_t size() const { return _size; }

    /**
     * @brief Check whether any buffer is currently held.
     * @return True while no buffer is held.
     */
    [[nodiscard]] bool empty() const { return _data == nullptr; }

    /**
     * @brief Heap-backed allocation.
     * @param size The requested buffer size.
     * @return True on success, false if already allocated.
     */
    bool allocate(off64_t size) {
        if (_data != nullptr) {
            return false; // avoid leaking an already-active buffer
        }
        return storage_.allocate(_data, _size, size);
    }

    /**
     * @brief mmap-backed allocation of a persistent file.
     * @param path Backing file path for the mmap allocation.
     * @param size The requested buffer size.
     * @return True on success; false on failure or on a backing that does not map files.
     */
    bool allocate(const std::filesystem::path &path, off64_t size) {
        if (_data != nullptr) {
            return false; // avoid leaking an already-active buffer
        }
        return storage_.allocate(_data, _size, path, size);
    }

    /**
     * @brief Shrink a mapped-permanent buffer to its committed size and close its backing fd.
     * @param size The committed size to retain.
     * @return True on success; false for storage interfaces that cannot commit.
     */
    bool commit(off64_t size) { return storage_.commit(_size, size); }

    /**
     * @brief Grow the buffer to at least @p data_size, keeping existing data at the same offsets.
     * @param data_size Required minimum new buffer size.
     * @param sectors Sparse data regions [start, end) to preserve in the new buffer.
     * @return Pointer to the new buffer base, or nullptr on failure (the old buffer is kept).
     */
    char *grow(off64_t data_size, const std::vector<std::pair<off64_t, off64_t>> &sectors) {
        const off64_t new_size = std::max(data_size, computeAllocableMemQuota(_size * 2));
        if (!storage_.grow(_data, _size, new_size, sectors)) {
            return nullptr;
        }
        return _data;
    }

    /** @brief Free all owned memory and resources. */
    void release() {
        storage_.freeBuffer(_data);
        _data = nullptr;
        _size = 0;
    }
};

#endif // CAPIO_SERVER_STORAGE_BUFFER_BUFFER_HPP
