#include "storage/file/metadata.hpp"

#include <gtest/gtest.h>

#include <sys/stat.h>

#include "common/requests.hpp"

TEST(FileMetadataTest, InitializesRegularFilesAndDirectories) {
    FileMetadata file;
    const auto file_stat = file.stat();
    EXPECT_TRUE(S_ISREG(file_stat.st_mode));
    EXPECT_EQ(file_stat.st_mode & 07777, 0644);

    FileMetadata directory(true);
    const auto directory_stat = directory.stat();
    EXPECT_TRUE(S_ISDIR(directory_stat.st_mode));
    EXPECT_EQ(directory_stat.st_mode & 07777, 0755);
}

TEST(FileMetadataTest, StoresMetadataAndUpdatesSelectedAttributes) {
    FileMetadata metadata;
    struct stat stored{};
    stored.st_mode = S_IFREG | 0600;
    stored.st_uid  = 123;
    stored.st_gid  = 456;
    metadata.store(stored);

    metadata.setAttributes(0640, CAPIO_ATTRIBUTE_UNCHANGED, 789);
    auto current = metadata.stat();
    EXPECT_TRUE(S_ISREG(current.st_mode));
    EXPECT_EQ(current.st_mode & 07777, 0640);
    EXPECT_EQ(current.st_uid, 123U);
    EXPECT_EQ(current.st_gid, 789U);

    metadata.setAttributes(static_cast<mode_t>(CAPIO_ATTRIBUTE_UNCHANGED), 321,
                           CAPIO_ATTRIBUTE_UNCHANGED);
    current = metadata.stat();
    EXPECT_EQ(current.st_mode & 07777, 0640);
    EXPECT_EQ(current.st_uid, 321U);
    EXPECT_EQ(current.st_gid, 789U);
}

TEST(FileMetadataTest, MarksModificationAndCreationTimes) {
    FileMetadata metadata;
    struct stat stored{};
    stored.st_atim = {1, 2};
    stored.st_mtim = {3, 4};
    stored.st_ctim = {5, 6};
    metadata.store(stored);

    metadata.markModified();
    auto current = metadata.stat();
    EXPECT_EQ(current.st_atim.tv_sec, 1);
    EXPECT_EQ(current.st_atim.tv_nsec, 2);
    EXPECT_EQ(current.st_mtim.tv_sec, current.st_ctim.tv_sec);
    EXPECT_EQ(current.st_mtim.tv_nsec, current.st_ctim.tv_nsec);

    metadata.markCreated();
    current = metadata.stat();
    EXPECT_EQ(current.st_atim.tv_sec, current.st_mtim.tv_sec);
    EXPECT_EQ(current.st_atim.tv_nsec, current.st_mtim.tv_nsec);
    EXPECT_EQ(current.st_mtim.tv_sec, current.st_ctim.tv_sec);
    EXPECT_EQ(current.st_mtim.tv_nsec, current.st_ctim.tv_nsec);
}
