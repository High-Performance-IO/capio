/**
 * @file mapped.hpp
 * @brief Memory-mapped file storage strategy for FileBuffer.
 */

#ifndef CAPIO_SERVER_STORAGE_BUFFER_MAPPED_HPP
#define CAPIO_SERVER_STORAGE_BUFFER_MAPPED_HPP

/**
 * @brief Memory-mapped allocation strategy for FileBuffer.
 *
 * Maps a persistent file on disk with `MAP_SHARED` so writes land directly in the backing file.
 * Used by `CapioFile` for permanent regular files hosted on their home node.
 */
struct MappedStorageInterface {
    int _fd          = -1; ///< Backing file descriptor, or -1 when closed or unallocated.
    off64_t _map_len = 0;  ///< Full mmap length retained so freeBuffer() unmaps the entire region.

    /**
     * @brief Create and map the backing file at @p path, capped by available memory.
     * @param data Buffer base pointer, updated to the mapped address on success or nullptr on
     * mmap failure.
     * @param size Logical buffer size in bytes, updated to the capped allocation size.
     * @param path Real path of the backing file to open or create.
     * @param requested Desired buffer size in bytes.
     * @return True on success; false if open, ftruncate, or mmap fails (closing the fd).
     */
    bool allocate(char *&data, off64_t &size, const std::filesystem::path &path,
                  const off64_t requested) {
        size = computeAllocableMemQuota(requested);
        _fd  = ::open(path.c_str(), O_RDWR | O_CREAT, S_IRWXU | S_IRGRP | S_IROTH);
        if (_fd < 0 || ftruncate(_fd, size) == -1) {
            if (_fd >= 0) {
                ::close(_fd);
                _fd = -1;
            }
            return false;
        }
        data = static_cast<char *>(mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, _fd, 0));
        if (data == MAP_FAILED) {
            ::close(_fd);
            _fd  = -1;
            data = nullptr;
            return false;
        }
        _map_len = size;
        return true;
    }

    /**
     * @brief Truncate the backing file to @p committed and close its file descriptor.
     *
     * Preserves `_map_len` so the mapping remains valid for reads until `freeBuffer()` unmaps
     * the full mapped region.
     *
     * @param size Logical buffer size in bytes, updated to @p committed on success.
     * @param committed Final file size in bytes to retain on disk.
     * @return True on success; false if ftruncate or close fails.
     */
    bool commit(off64_t &size, const off64_t committed) {
        if (ftruncate(_fd, committed) == -1) {
            return false;
        }
        size = committed;
        if (::close(_fd) == -1) {
            return false;
        }
        _fd = -1;
        return true;
    }

    /**
     * @brief Extend the backing file to @p new_size and remap it with `mremap`.
     *
     * Because the data already resides in the mapped file, no sector-by-sector copy is performed.
     *
     * @param data Buffer base pointer, updated to the remapped address on success.
     * @param size Logical buffer size in bytes, updated to @p new_size on success.
     * @param new_size New buffer size in bytes.
     * @return True on success; false if already committed (fd closed) or on ftruncate/mremap
     * failure.
     */
    bool grow(char *&data, off64_t &size, const off64_t new_size,
              const std::vector<std::pair<off64_t, off64_t>> &) {
        if (_fd < 0 || ftruncate(_fd, new_size) == -1) {
            return false;
        }
        void *const nb = mremap(data, _map_len, new_size, MREMAP_MAYMOVE);
        if (nb == MAP_FAILED) {
            return false;
        }
        data     = static_cast<char *>(nb);
        size     = new_size;
        _map_len = new_size;
        return true;
    }

    /**
     * @brief Unmap the memory-mapped region and close the backing file descriptor if still open.
     * @param data Mapped buffer base pointer (may be nullptr).
     */
    void freeBuffer(char *data) {
        if (data != nullptr) {
            ::munmap(data, _map_len);
        }
        if (_fd >= 0) {
            ::close(_fd);
            _fd = -1;
        }
        _map_len = 0;
    }
};
#endif // CAPIO_SERVER_STORAGE_BUFFER_MAPPED_HPP
