#ifndef CAPIO_TEST_UNIT_POSIX_FILE_OBJECT_HPP
#define CAPIO_TEST_UNIT_POSIX_FILE_OBJECT_HPP

#include <gtest/gtest.h>

#include <memory>

#include <fcntl.h>

#include "utils/file_object.hpp"

TEST(FileObjectTest, ACopyIsAnObjectOfItsOwnThatSharesTheOffset) {
    const auto file = std::make_shared<FileObject>("/capio/f", 10, 20, O_RDWR, false);
    EXPECT_EQ(file->path(), "/capio/f");
    EXPECT_EQ(file->offset(), 10);
    EXPECT_EQ(file->size(), 20);
    EXPECT_EQ(file->flags(), O_RDWR);

    const auto copy = std::dynamic_pointer_cast<FileObject>(file->duplicate());
    ASSERT_NE(copy, nullptr);
    EXPECT_NE(copy, file);
    EXPECT_EQ(copy->path(), "/capio/f");
    EXPECT_EQ(copy->size(), 20);
    EXPECT_EQ(copy->offsetAddress(), file->offsetAddress());

    // The offset is shared, what is not of the offset is not
    copy->setOffset(30);
    EXPECT_EQ(file->offset(), 30);
    copy->setPath("/capio/g");
    copy->setFlags(O_RDONLY);
    EXPECT_EQ(file->path(), "/capio/f");
    EXPECT_EQ(file->flags(), O_RDWR);
}

TEST(FileObjectTest, ACopyClosesOnExecByItself) {
    const auto file = std::make_shared<FileObject>("/capio/f", 0, 0, O_RDONLY, true);
    const auto copy = file->duplicate();
    EXPECT_TRUE(copy->cloexec());
    copy->setCloexec(false);
    EXPECT_TRUE(file->cloexec());
}

#endif // CAPIO_TEST_UNIT_POSIX_FILE_OBJECT_HPP
