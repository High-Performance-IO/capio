#ifndef CAPIO_POSIX_UTILS_DESCRIPTOR_OBJECT_HPP
#define CAPIO_POSIX_UTILS_DESCRIPTOR_OBJECT_HPP

#include <memory>

/**
 * What a descriptor of the FileDescriptorTable stands for: a CAPIO file (FileObject), or something
 * else that CAPIO serves (e.g. an io_uring ring). The table keeps the object with the descriptor,
 * so that close, close_range, dup, fork and exec treat every descriptor alike, and whoever needs
 * what only one kind has asks the table (see FileDescriptorTable::isFile) or casts the object.
 *
 * Each descriptor has an object of its own, also a copy made by dup: its number, its status flags
 * and whether it closes on exec are properties of the descriptor, and are kept here. What the
 * copies share (the offset of a file, the state of a ring) is up to the class: see duplicate.
 *
 * The table holds the objects as DescriptorObject, and gets back to the kind with
 * std::dynamic_pointer_cast (to FileObject, in the table's source file). This is on purpose:
 * - the base class stays free of what only one kind has (a path, an offset, a ring), and a new kind
 *   needs no change here;
 * - the cast is checked at run time, so an object of another kind gives nullptr, which is how
 *   isFile and findPath tell it, and never a wrong file;
 * - it needs run-time type information and a virtual base (the destructor is), and costs one type
 *   comparison per call, which is nothing next to the lock the table takes.
 * Whoever outside the table needs a kind asks object and casts it the same way, e.g. the ring PR
 * for its ring; a file is always asked through the table (path, offset, size, isFile).
 */
class DescriptorObject {
  private:
    int _fd = -1;
    int _flags;
    bool _cloexec;

  public:
    /**
     * @param flags the status flags and the access mode, as F_GETFL returns them
     * @param cloexec whether the descriptor closes on exec
     */
    DescriptorObject(const int flags, const bool cloexec) : _flags(flags), _cloexec(cloexec) {}

    virtual ~DescriptorObject() = default;

    /**
     * Called in the child of a fork, where the threads that held the locks of the object are gone:
     * the object makes its locks new. It does nothing by default.
     */
    virtual void afterFork() {}

    /**
     * The object of the copy that dup makes of the descriptor: an object of its own, that shares
     * with this one what the copies of a descriptor share. The table gives the copy its number.
     *
     * @return the object of the copy
     */
    virtual std::shared_ptr<DescriptorObject> duplicate() = 0;

    /// @return the number of the descriptor, -1 until the table has it
    [[nodiscard]] int fd() const { return _fd; }

    /// @param fd the number of the descriptor: the table sets it, when it adds the object
    void setFd(const int fd) { _fd = fd; }

    /// @return the status flags and the access mode
    [[nodiscard]] int flags() const { return _flags; }

    /// @param flags the new status flags and access mode
    void setFlags(const int flags) { _flags = flags; }

    /// @return whether the descriptor closes on exec
    [[nodiscard]] bool cloexec() const { return _cloexec; }

    /// @param cloexec whether the descriptor closes on exec
    void setCloexec(const bool cloexec) { _cloexec = cloexec; }
};

#endif // CAPIO_POSIX_UTILS_DESCRIPTOR_OBJECT_HPP
