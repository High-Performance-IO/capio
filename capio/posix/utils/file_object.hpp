#ifndef CAPIO_POSIX_UTILS_FILE_OBJECT_HPP
#define CAPIO_POSIX_UTILS_FILE_OBJECT_HPP

#include <memory>
#include <string>
#include <utility>

#include <sys/types.h>

#include "utils/descriptor_object.hpp"

/**
 * A CAPIO file open on a descriptor: its path, offset and size. The copies of a descriptor
 * (dup) share the offset.
 *
 * The object is not synchronised: the FileDescriptorTable that holds it locks around every use.
 */
class FileObject final : public DescriptorObject {
  private:
    std::string _path;
    std::shared_ptr<off64_t> _offset; ///< shared by the copies of the descriptor (dup)
    off64_t _size;

    /**
     * A copy of @p other, which shares its offset.
     *
     * @param other the file to copy
     */
    explicit FileObject(const FileObject &other) = default;

  public:
    /**
     * @param path the path of the file
     * @param offset where the next read or write happens
     * @param size the size of the file when it was opened
     * @param flags the status flags and the access mode, as F_GETFL returns them
     * @param cloexec whether the descriptor closes on exec
     */
    FileObject(std::string path, off64_t offset, off64_t size, int flags, bool cloexec);

    /// @return a new object for the copy of the descriptor, which shares the offset of this one
    std::shared_ptr<DescriptorObject> duplicate() override;

    /// @return the path of the file
    [[nodiscard]] const std::string &path() const { return _path; }

    /// @param path the new path of the file (rename)
    void setPath(std::string path) { _path = std::move(path); }

    /// @return the offset
    [[nodiscard]] off64_t offset() const { return *_offset; }

    /// @param offset the new offset, which the copies of the descriptor share
    void setOffset(const off64_t offset) { *_offset = offset; }

    /// @return where the offset is kept: the same address for the copies that share it
    [[nodiscard]] const off64_t *offsetAddress() const { return _offset.get(); }

    /// @return the size of the file when it was opened
    [[nodiscard]] off64_t size() const { return _size; }
};

#endif // CAPIO_POSIX_UTILS_FILE_OBJECT_HPP
