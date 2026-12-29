#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <type_traits>
#include <vector>

#include <dirent.h>

#include "storage/DTO/file_bytes.hpp"
#include "storage/DTO/file_info.hpp"
#include "storage/directory_entry_formatter.hpp"
#include "storage/fd_table.hpp"
#include "storage/fd_table_base.hpp"
#include "storage/fs_fd_table.hpp"
#include "storage/inspection.hpp"
#include "storage/manager.hpp"

static_assert(std::is_same_v<StorageManager::FileInfo, DTO::FileInfo>);
static_assert(std::is_same_v<StorageManager::FileBytes, DTO::FileBytes>);
static_assert(std::is_same_v<inspection::FileInfo, DTO::FileInfo>);
static_assert(std::is_same_v<inspection::FileBytes, DTO::FileBytes>);
static_assert(std::is_base_of_v<FdTableBase, FdTable>);
static_assert(std::is_base_of_v<FdTableBase, FsFdTable>);

TEST(FdTableTest, DuplicatesShareTheFileOffsetAndCanBeRemoved) {
    CapioFile file(false, false, 0, 0);
    file.open();
    file.addFd(100, 3);
    FdTable table;
    table.add(100, 3, "/file", file, 4);

    ASSERT_EQ(&table.get(100, 3), &file);
    EXPECT_EQ(table.getPath(100, 3), "/file");
    EXPECT_EQ(table.getFileOffset(100, 3), 4);

    table.dup(100, 3, 4);
    EXPECT_EQ(&table.get(100, 4), &file);
    table.setFileOffset(100, 4, 9);
    EXPECT_EQ(table.getFileOffset(100, 3), 9);

    table.removeFromTid(100, 3);
    EXPECT_TRUE(table.getPath(100, 3).empty());
    EXPECT_EQ(table.getFileDescriptors(100), std::vector<int>{4});
}

TEST(FsFdTableTest, CopiesAndRemovesProcessDescriptors) {
    FsFdTable table;
    table.add(100, 3, "/file");
    table.dup(100, 3, 4);

    EXPECT_TRUE(table.owns(100, 4));
    EXPECT_EQ(table.getPath(100, 4), "/file");
    const auto removed = table.remove(100, 3);
    ASSERT_TRUE(removed.has_value());
    EXPECT_EQ(*removed, "/file");
    EXPECT_FALSE(table.owns(100, 3));
    EXPECT_EQ(table.getPath(100, 3), "");
    EXPECT_TRUE(table.hasProcess(100));
    ASSERT_TRUE(table.remove(100, 4).has_value());
    EXPECT_FALSE(table.hasProcess(100));
}

TEST(FsFdTableTest, MovesAndForgetsPathsBelowADirectory) {
    FsFdTable table;
    table.add(100, 3, "/old/file");
    table.add(100, 4, "/other/file");

    table.moveAtOrBelow("/old", "/new");
    EXPECT_EQ(table.getPath(100, 3), "/new/file");
    EXPECT_EQ(table.getPath(100, 4), "/other/file");

    table.forgetAtOrBelow("/new");
    EXPECT_FALSE(table.owns(100, 3));
    EXPECT_TRUE(table.owns(100, 4));
}

TEST(DirectoryEntryFormatterTest, ConstructsRecordsAndSlicesThemWithOffsets) {
    const auto first  = DirectoryEntryFormatter::make("/dir/first", "first", DT_REG);
    const auto second = DirectoryEntryFormatter::make("/dir/second", "second", DT_DIR);
    const std::vector<linux_dirent64> entries{first, second};

    EXPECT_EQ(first.d_reclen, sizeof(linux_dirent64));
    EXPECT_EQ(first.d_type, DT_REG);
    EXPECT_STREQ(first.d_name, "first");
    EXPECT_EQ(second.d_type, DT_DIR);

    const auto selected =
        DirectoryEntryFormatter::slice(entries, static_cast<off64_t>(sizeof(linux_dirent64)),
                                       static_cast<off64_t>(2 * sizeof(linux_dirent64)));
    ASSERT_EQ(selected.size(), 1U);
    EXPECT_STREQ(selected[0].d_name, "second");
    EXPECT_EQ(selected[0].d_off, static_cast<off64_t>(2 * sizeof(linux_dirent64)));
    EXPECT_TRUE(DirectoryEntryFormatter::slice(entries, -1, -1).empty());
}

TEST(DirectoryEntryFormatterTest, ReadsRealDirectoriesWithoutRegistryLookup) {
    const auto directory =
        std::filesystem::temp_directory_path() / "capio-directory-entry-formatter-test";
    std::filesystem::remove_all(directory);
    ASSERT_TRUE(std::filesystem::create_directory(directory));
    std::ofstream(directory / "visible") << "data";
    std::ofstream(directory / "hidden.commit") << "token";

    const auto records = DirectoryEntryFormatter::read(directory);
    std::vector<std::string> names;
    for (const auto &record : records) {
        names.emplace_back(record.d_name);
    }

    EXPECT_EQ(names.size(), 3U);
    EXPECT_NE(std::find(names.begin(), names.end(), "."), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), ".."), names.end());
    EXPECT_NE(std::find(names.begin(), names.end(), "visible"), names.end());
    EXPECT_EQ(std::find(names.begin(), names.end(), "hidden.commit"), names.end());
    std::filesystem::remove_all(directory);
}
