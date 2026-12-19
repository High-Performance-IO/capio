#ifndef CAPIO_POSIX_UTILS_DESCRIPTOR_OBJECT_HPP
#define CAPIO_POSIX_UTILS_DESCRIPTOR_OBJECT_HPP

/**
 * What a descriptor stands for when it is not a CAPIO file, and CAPIO still serves it (e.g. an
 * io_uring ring, see CapioRing): the FileDescriptorTable keeps it with the descriptor, so that
 * close, close_range, dup and fork treat the descriptor as they do for a CAPIO file.
 */
class DescriptorObject {
  public:
    virtual ~DescriptorObject() = default;

    /**
     * Called in the child of a fork, where the threads that held the locks of the object are gone:
     * the object makes its locks new.
     */
    virtual void afterFork() {}
};

#endif // CAPIO_POSIX_UTILS_DESCRIPTOR_OBJECT_HPP
