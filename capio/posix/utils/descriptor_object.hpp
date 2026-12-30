/**
 * @file descriptor_object.hpp
 * @brief Polymorphic base class for descriptors tracked in `FileDescriptorTable`.
 */
#ifndef CAPIO_POSIX_UTILS_DESCRIPTOR_OBJECT_HPP
#define CAPIO_POSIX_UTILS_DESCRIPTOR_OBJECT_HPP

#include <memory>

/**
 * @brief Base class for an entry stored in `FileDescriptorTable`.
 *
 * Represents either a CAPIO file (`FileObject`) or another CAPIO-tracked resource such as an
 * `io_uring` instance (`CapioRing`). Storing all tracked descriptors under a common base allows
 * descriptor-level operations (`close`, `close_range`, `dup`, `fcntl`, `fork`, and `exec`) to
 * handle every entry uniformly, while file-specific handlers query `FileDescriptorTable::isFile()`
 * or cast the retrieved object to its concrete subtype.
 *
 * Each descriptor—including duplicates created by `dup`—owns its own `DescriptorObject` storing
 * per-descriptor attributes (descriptor number, status flags, and close-on-exec flag). Any state
 * shared among duplicated descriptors (such as a file's shared offset or an `io_uring` mapping) is
 * managed by the concrete subclass via `duplicate()`.
 *
 * `FileDescriptorTable` narrows entries to `FileObject` with `std::dynamic_pointer_cast`. This
 * keeps `DescriptorObject` free of subtype-specific fields, ensures checked runtime downcasts so
 * non-file descriptors are never mistaken for files, and lets external subsystems (such as
 * `CapioUring` casting to `CapioRing`) inspect their own subtypes via
 * `FileDescriptorTable::object()`.
 */
class DescriptorObject {
  private:
    int _fd = -1;  ///< Descriptor number assigned by `FileDescriptorTable`, or `-1` until inserted.
    int _flags;    ///< Descriptor status flags and access mode as returned by `F_GETFL`.
    bool _cloexec; ///< Whether the descriptor is marked close-on-exec (`FD_CLOEXEC`).

  public:
    /**
     * @brief Construct a descriptor entry with initial status flags and close-on-exec state.
     *
     * @param flags Status flags and access mode, as returned by `F_GETFL`.
     * @param cloexec Whether the descriptor closes on `exec`.
     */
    DescriptorObject(const int flags, const bool cloexec) : _flags(flags), _cloexec(cloexec) {}

    /// @brief Virtual destructor enabling polymorphic deletion and RTTI downcasts.
    virtual ~DescriptorObject() = default;

    /**
     * @brief Reinitialize internal synchronization primitives in a forked child process.
     *
     * Invoked from `FileDescriptorTable::afterFork()` after `fork()`, when threads that may have
     * held locks in the parent no longer exist in the child. Does nothing by default.
     */
    virtual void afterFork() {}

    /**
     * @brief Create a duplicated descriptor entry for `dup`, `dup2`, `dup3`, or `F_DUPFD`.
     *
     * Returns a distinct `DescriptorObject` instance that shares any underlying open-file or
     * resource state with this instance. `FileDescriptorTable::dup()` assigns the new descriptor
     * number and `cloexec` flag on the returned copy.
     *
     * @return Newly allocated `DescriptorObject` for the duplicated descriptor.
     */
    virtual std::shared_ptr<DescriptorObject> duplicate() = 0;

    /**
     * @brief Return the descriptor number associated with this entry.
     *
     * @return Descriptor number, or `-1` until inserted into `FileDescriptorTable`.
     */
    [[nodiscard]] int fd() const { return _fd; }

    /**
     * @brief Set the descriptor number associated with this entry.
     *
     * @param fd Descriptor number assigned when the object is inserted into `FileDescriptorTable`.
     */
    void setFd(const int fd) { _fd = fd; }

    /**
     * @brief Return the descriptor's status flags and access mode.
     *
     * @return Status flags and access mode bitmask.
     */
    [[nodiscard]] int flags() const { return _flags; }

    /**
     * @brief Update the descriptor's status flags and access mode.
     *
     * @param flags New status flags and access mode bitmask.
     */
    void setFlags(const int flags) { _flags = flags; }

    /**
     * @brief Check whether the descriptor is marked close-on-exec.
     *
     * @return `true` if `FD_CLOEXEC` is set, `false` otherwise.
     */
    [[nodiscard]] bool cloexec() const { return _cloexec; }

    /**
     * @brief Update the descriptor's close-on-exec flag.
     *
     * @param cloexec `true` to mark the descriptor close-on-exec, `false` otherwise.
     */
    void setCloexec(const bool cloexec) { _cloexec = cloexec; }
};

#endif // CAPIO_POSIX_UTILS_DESCRIPTOR_OBJECT_HPP
