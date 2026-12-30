/**
 * @file heap.hpp
 * @brief Heap-backed storage strategy for FileBuffer.
 */

#ifndef CAPIO_SERVER_STORAGE_BUFFER_HEAP_HPP
#define CAPIO_SERVER_STORAGE_BUFFER_HEAP_HPP

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

/**
 * @brief Heap allocation strategy for FileBuffer.
 *
 * Allocates and manages in-memory byte arrays using `new[]`/`delete[]`. Used for non-permanent
 * files, remote copies, and directory buffers.
 */
struct HeapStorageInterface {
    /**
     * @brief Allocate a heap buffer capped by available host/cgroup memory.
     * @param data Buffer base pointer, updated to the newly allocated array.
     * @param size Logical buffer size in bytes, updated to the capped allocation size.
     * @param requested Desired buffer size in bytes.
     * @return True on success.
     */
    bool allocate(char *&data, off64_t &size, const off64_t requested) {
        size = computeAllocableMemQuota(requested);
        data = new char[size];
        return true;
    }

    /**
     * @brief Reallocate the buffer into a new heap block of @p new_size, copying valid sectors.
     *
     * Only byte ranges present in @p sectors and within both the old and new buffer bounds are
     * copied; unrecorded holes are skipped.
     *
     * @param data Buffer base pointer, updated to the new allocation.
     * @param size Logical buffer size in bytes, updated to @p new_size.
     * @param new_size New buffer size in bytes.
     * @param sectors Sparse `[start, end)` data regions to preserve in the new buffer.
     * @return True on success.
     */
    bool grow(char *&data, off64_t &size, const off64_t new_size,
              const std::vector<std::pair<off64_t, off64_t>> &sectors) {
        char *const nb = new char[new_size];
        // Only what the old buffer holds: a sector past its end has no data in it to keep
        for (const auto &[lo, hi] : sectors) {
            const off64_t end = std::min({hi, size, new_size});
            if (lo < end) {
                memcpy(nb + lo, data + lo, end - lo);
            }
        }
        delete[] data;
        data = nb;
        size = new_size;
        return true;
    }

    /**
     * @brief No-op commit handler for heap buffers.
     * @return Always false, because heap buffers are not backed by a persistent file.
     */
    bool commit(off64_t &, off64_t) { return false; }

    /**
     * @brief Release the heap buffer.
     * @param data Pointer to the heap allocation to delete (may be nullptr).
     */
    void freeBuffer(const char *data) { delete[] data; }
};

#endif // CAPIO_SERVER_STORAGE_BUFFER_HEAP_HPP
