#ifndef CAPIO_TEST_UNIT_POSIX_DESCRIPTOR_OBJECT_HPP
#define CAPIO_TEST_UNIT_POSIX_DESCRIPTOR_OBJECT_HPP

#include <memory>

#include <fcntl.h>

#include "utils/descriptor_object.hpp"

namespace {

/// @brief An object that a descriptor stands for, which counts the forks it saw
struct TestObject final : DescriptorObject {
    std::shared_ptr<int> state = std::make_shared<int>(0); ///< shared by the copies (dup)
    int forks                  = 0;

    explicit TestObject(const bool cloexec = true) : DescriptorObject(O_RDWR, cloexec) {}

    void afterFork() override { ++forks; }

    std::shared_ptr<DescriptorObject> duplicate() override {
        auto copy   = std::make_shared<TestObject>(cloexec());
        copy->state = state;
        copy->setFlags(flags());
        return copy;
    }
};

} // namespace

#endif // CAPIO_TEST_UNIT_POSIX_DESCRIPTOR_OBJECT_HPP
