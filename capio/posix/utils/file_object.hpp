/**
 * @file file_object.hpp
 * @brief `DescriptorObject` subclass representing an open CAPIO file descriptor.
 */
#ifndef CAPIO_POSIX_UTILS_FILE_OBJECT_HPP
#define CAPIO_POSIX_UTILS_FILE_OBJECT_HPP

#include <memory>
#include <string>
#include <utility>

#include <sys/types.h>

#include "common/platform.hpp"
#include "utils/descriptor_object.hpp"

/**
 * @brief `FileDescriptorTable` entry representing an open CAPIO file or directory.
 *
 * Stores the file's normalized client path, its current file offset (shared across descriptors
 * duplicated with `dup`, `dup2`, `dup3`, or `F_DUPFD`), and its initial size at open time.
 *
 * `FileObject` performs no internal locking; callers access it exclusively through
 * `FileDescriptorTable`, which synchronizes all reads and updates.
 */
class FileObject final : public DescriptorObject {
  private:
    std::string _path;                ///< Normalized CAPIO path associated with this descriptor.
    std::shared_ptr<off64_t> _offset; ///< Shared file offset across duplicated descriptors (`dup`).
    off64_t _size;                    ///< File size observed when the descriptor was opened.

    /**
     * @brief Copy-construct a `FileObject` sharing @p other's offset pointer.
     *
     * @param other File entry to duplicate.
     */
    explicit FileObject(const FileObject &other) = default;

  public:
    /**
     * @brief Construct a `FileObject` for a newly opened CAPIO descriptor.
     *
     * @param path Normalized path of the opened CAPIO file or directory.
     * @param offset Initial file offset for the next read or write.
     * @param size Size of the file when opened.
     * @param flags Status flags and access mode, as returned by `F_GETFL`.
     * @param cloexec Whether the descriptor is marked close-on-exec.
     */
    FileObject(std::string path, off64_t offset, off64_t size, int flags, bool cloexec);

    /**
     * @brief Duplicate this file descriptor entry, sharing its underlying file offset.
     *
     * @return New `FileObject` sharing `_offset` with this instance.
     */
    std::shared_ptr<DescriptorObject> duplicate() override;

    /**
     * @brief Return the path of the open CAPIO file.
     *
     * @return Normalized client path of the file.
     */
    [[nodiscard]] const std::string &path() const { return _path; }

    /**
     * @brief Update the path of the open file (for example after `rename`).
     *
     * @param path New normalized path of the file.
     */
    void setPath(std::string path) { _path = std::move(path); }

    /**
     * @brief Return the current file offset.
     *
     * @return Current byte offset of the open file description.
     */
    [[nodiscard]] off64_t offset() const { return *_offset; }

    /**
     * @brief Update the shared file offset for this descriptor and all its `dup` copies.
     *
     * @param offset New byte offset.
     */
    void setOffset(const off64_t offset) { *_offset = offset; }

    /**
     * @brief Return the address of the shared offset storage.
     *
     * Two `FileObject` instances return the same address if and only if they share their open-file
     * offset (via `dup` or restoration from an `exec` snapshot).
     *
     * @return Pointer to the shared `off64_t` offset.
     */
    [[nodiscard]] const off64_t *offsetAddress() const { return _offset.get(); }

    /**
     * @brief Return the size of the file recorded when it was opened.
     *
     * @return Initial file size in bytes.
     */
    [[nodiscard]] off64_t size() const { return _size; }
};

#endif // CAPIO_POSIX_UTILS_FILE_OBJECT_HPP
