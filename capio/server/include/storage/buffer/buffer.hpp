/**
 * @file buffer.hpp
 * @brief Templated RAII file buffer and memory-quota helper for CapioFile storage.
 */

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

/**
 * @brief Compute the maximum allocable memory for a CapioFile buffer.
 *
 * Caps requested heap and mmap buffer allocations so they never exceed the available memory at
 * allocation time. Available memory is the minimum of host availability and the process cgroup
 * (v1 or v2) limit; cgroup paths and limits are resolved once on first use and usage is re-read
 * on each call.
 *
 * The policy is selected at build time via `CAPIO_MEMORY_CHECKS`:
 * - `full`: host `MemAvailable` from `/proc/meminfo`, capped by cgroup
 *   `limit - (usage - reclaimable page cache)`.
 * - `fast`: host free memory via `sysconf(_SC_AVPHYS_PAGES)`, capped by cgroup `limit - usage`.
 * - `none`: no check; always returns @p requested_size.
 *
 * Declared before the storage interfaces so their inline methods can call it; defined in
 * `storage_allocator.cpp`.
 *
 * @param requested_size Desired buffer size in bytes.
 * @return Allocable byte count, capped to available host/cgroup memory when checks are enabled.
 */
off64_t computeAllocableMemQuota(off64_t requested_size);

#include "heap.hpp"
#include "mapped.hpp"

/**
 * @brief RAII data buffer backing a CapioFile.
 *
 * Owns a single buffer pointer and logical size, releasing resources on destruction and forwarding
 * storage-specific allocation, growth, commit, and deallocation operations to @p StorageInterface.
 * `CapioFile` stores a `std::variant` of `FileBuffer<HeapStorageInterface>` (in-memory files) and
 * `FileBuffer<MappedStorageInterface>` (persistent memory-mapped files).
 *
 * @tparam StorageInterface Strategy holding the per-storage state and logic
 * (`HeapStorageInterface` or `MappedStorageInterface`).
 */
template <class StorageInterface> class FileBuffer {
    char *_data   = nullptr;   ///< Buffer base pointer, or nullptr when not allocated.
    off64_t _size = 0;         ///< Logical buffer size in bytes exposed to the caller.
    StorageInterface storage_; ///< Storage-specific allocation strategy instance.

  public:
    /** @brief Construct an empty, unallocated buffer. */
    FileBuffer() = default;

    /** @brief Release any owned memory or file mapping. */
    ~FileBuffer() { release(); }

    /** @brief Copy construction is disabled because buffers own unique allocations. */
    FileBuffer(const FileBuffer &) = delete;

    /** @brief Copy assignment is disabled because buffers own unique allocations. */
    FileBuffer &operator=(const FileBuffer &) = delete;

    /**
     * @brief Get the buffer base pointer.
     * @return Pointer to the buffer base, or nullptr when not allocated.
     */
    [[nodiscard]] char *data() const { return _data; }

    /**
     * @brief Get the logical size of the buffer.
     * @return Logical buffer size in bytes exposed to the caller.
     */
    [[nodiscard]] off64_t size() const { return _size; }

    /**
     * @brief Check whether any buffer is currently held.
     * @return True while no buffer is allocated.
     */
    [[nodiscard]] bool empty() const { return _data == nullptr; }

    /**
     * @brief Allocate a heap-backed buffer.
     * @param size Requested buffer size in bytes.
     * @return True on success, or false if a buffer is already allocated or allocation fails.
     */
    bool allocate(off64_t size) {
        if (_data != nullptr) {
            return false; // avoid leaking an already-active buffer
        }
        return storage_.allocate(_data, _size, size);
    }

    /**
     * @brief Allocate an mmap-backed buffer for a persistent file.
     * @param path Real backing file path on disk for the mmap allocation.
     * @param size Requested buffer size in bytes.
     * @return True on success, or false if already allocated or if mapping fails.
     */
    bool allocate(const std::filesystem::path &path, off64_t size) {
        if (_data != nullptr) {
            return false; // avoid leaking an already-active buffer
        }
        return storage_.allocate(_data, _size, path, size);
    }

    /**
     * @brief Shrink a mapped-permanent buffer to its committed size and close its backing fd.
     * @param size Committed file size in bytes to retain on disk.
     * @return True on success, or false for storage strategies that cannot commit or on error.
     */
    bool commit(off64_t size) { return storage_.commit(_size, size); }

    /**
     * @brief Grow the buffer to at least @p data_size while preserving existing sector data.
     *
     * Computes the target size as the maximum of @p data_size and
     * `computeAllocableMemQuota(_size * 2)` before delegating to the storage strategy.
     *
     * @param data_size Required minimum new buffer size in bytes.
     * @param sectors Sparse `[start, end)` data regions to preserve across reallocation.
     * @return Pointer to the new buffer base, or nullptr on failure (the old buffer is kept).
     */
    char *grow(off64_t data_size, const std::vector<std::pair<off64_t, off64_t>> &sectors) {
        const off64_t new_size = std::max(data_size, computeAllocableMemQuota(_size * 2));
        if (!storage_.grow(_data, _size, new_size, sectors)) {
            return nullptr;
        }
        return _data;
    }

    /** @brief Free all owned memory and backing resources and reset the buffer to empty. */
    void release() {
        storage_.freeBuffer(_data);
        _data = nullptr;
        _size = 0;
    }
};

#endif // CAPIO_SERVER_STORAGE_BUFFER_BUFFER_HPP
