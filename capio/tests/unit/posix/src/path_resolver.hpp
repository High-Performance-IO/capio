#ifndef CAPIO_TEST_UNIT_POSIX_PATH_RESOLVER_HPP
#define CAPIO_TEST_UNIT_POSIX_PATH_RESOLVER_HPP

#include <gtest/gtest.h>

#include <filesystem>

#include <fcntl.h>

#include <string>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "calf/SyscallLogger.h"

#include "file_descriptor_table.hpp" // MockSyscalls, exitChild
#include "utils/path_resolver.hpp"
#include "utils/process_state.hpp"

class PathResolverTest : public testing::Test {
  protected:
    static void SetUpTestSuite() {
        process_state = new ProcessState();
        fd_table      = &process_state->getFdTable();
    }

    static void TearDownTestSuite() {
        delete process_state;
        process_state = nullptr;
        fd_table      = nullptr;
    }
};

// CAPIO registers a directory as mkdir names it, without "." or a trailing slash, as realpath
// would: every other spelling of the same path must reach the same entry.
TEST_F(PathResolverTest, TestNormalPathDropsDotsAndTrailingSlashes) {
    EXPECT_EQ(PathResolver::normalPath("/capio/d/."), "/capio/d");
    EXPECT_EQ(PathResolver::normalPath("/capio/d/"), "/capio/d");
    EXPECT_EQ(PathResolver::normalPath("/capio/d//"), "/capio/d");
    EXPECT_EQ(PathResolver::normalPath("/capio/d/x/.."), "/capio/d");
    EXPECT_EQ(PathResolver::normalPath("/capio/./d"), "/capio/d");
    EXPECT_EQ(PathResolver::normalPath("/"), "/");
}

TEST(IsPrefixTest, APathIsInsideItselfAndItsParents) {
    EXPECT_TRUE(PathResolver::isPrefix("/capio", "/capio"));
    EXPECT_TRUE(PathResolver::isPrefix("/capio", "/capio/f"));
    EXPECT_TRUE(PathResolver::isPrefix("/capio", "/capio/d/f"));
    EXPECT_TRUE(PathResolver::isPrefix("/", "/capio"));
}

TEST(IsPrefixTest, ALongerNameIsNotInside) {
    EXPECT_FALSE(PathResolver::isPrefix("/capio", "/capio2"));
    EXPECT_FALSE(PathResolver::isPrefix("/capio", "/capi"));
    EXPECT_FALSE(PathResolver::isPrefix("/capio/d", "/capio"));
    EXPECT_FALSE(PathResolver::isPrefix("/capio", "/other/capio"));
}

// Only a first component ".." leaves the directory: "..f" is a name like any other
TEST(IsPrefixTest, NamesStartingWithTwoDotsAreInside) {
    EXPECT_TRUE(PathResolver::isPrefix("/capio", "/capio/..f"));
    EXPECT_TRUE(PathResolver::isPrefix("/capio", "/capio/..."));
    EXPECT_TRUE(PathResolver::isPrefix("/capio", "/capio/d/..f"));
}

TEST_F(PathResolverTest, TestAbsolutePathsInCapioDirWhenPathExists) {
    const std::filesystem::path PATHNAME = PathResolver::capioDir() / "test";
    EXPECT_NE(mkdir(PATHNAME.c_str(), S_IRWXU), -1);
    EXPECT_EQ(access(PATHNAME.c_str(), F_OK), 0);
    EXPECT_EQ(PathResolver::posixRealpath(PATHNAME), PATHNAME);
    EXPECT_NE(rmdir(PATHNAME.c_str()), -1);
    EXPECT_NE(access(PATHNAME.c_str(), F_OK), 0);
}

TEST_F(PathResolverTest, TestAbsolutePathsInCapioDirWhenPathDoesNotExist) {
    const std::filesystem::path PATHNAME = PathResolver::capioDir() / "test";
    EXPECT_EQ(PathResolver::posixRealpath(PATHNAME), PATHNAME);
}

TEST_F(PathResolverTest, TestAbsolutePathsOutsideCapioDirWhenPathExists) {
    const std::filesystem::path PATHNAME = "/tmp/test";
    EXPECT_NE(mkdir(PATHNAME.c_str(), S_IRWXU), -1);
    EXPECT_EQ(access(PATHNAME.c_str(), F_OK), 0);
    EXPECT_EQ(PathResolver::posixRealpath(PATHNAME), PATHNAME);
    EXPECT_NE(rmdir(PATHNAME.c_str()), -1);
    EXPECT_NE(access(PATHNAME.c_str(), F_OK), 0);
}

TEST_F(PathResolverTest, TestAbsolutePathOutsideCapioDirWhenPathDoesNotExist) {
    const std::filesystem::path PATHNAME = "/tmp/test";
    EXPECT_EQ(PathResolver::posixRealpath(PATHNAME), PATHNAME);
}

TEST_F(PathResolverTest, TestRelativePathsInCapioDirWhenCwdIsCapioDir) {
    const std::filesystem::path &capio_dir = PathResolver::capioDir();
    const std::filesystem::path PATHNAME   = capio_dir / "test";
    process_state->setCurrentDir(capio_dir);
    EXPECT_NE(mkdir(PATHNAME.c_str(), S_IRWXU), -1);
    EXPECT_EQ(access(PATHNAME.c_str(), F_OK), 0);
    EXPECT_EQ(PathResolver::posixRealpath("test"), PATHNAME);
    EXPECT_NE(rmdir(PATHNAME.c_str()), -1);
    EXPECT_NE(access(PATHNAME.c_str(), F_OK), 0);
}

TEST_F(PathResolverTest, TestRelativePathsInCapioDirWhenCwdIsParentOfCapioDir) {
    const std::filesystem::path &capio_dir = PathResolver::capioDir();
    const std::filesystem::path PATHNAME   = capio_dir / "test";
    process_state->setCurrentDir(capio_dir.parent_path());
    EXPECT_NE(mkdir(PATHNAME.c_str(), S_IRWXU), -1);
    EXPECT_EQ(access(PATHNAME.c_str(), F_OK), 0);
    EXPECT_EQ(PathResolver::posixRealpath(capio_dir.filename() / "test"), PATHNAME);
    EXPECT_NE(rmdir(PATHNAME.c_str()), -1);
    EXPECT_NE(access(PATHNAME.c_str(), F_OK), 0);
}

TEST_F(PathResolverTest, APathIsNamedFromCapioDir) {
    const std::filesystem::path &capio_dir = PathResolver::capioDir();
    EXPECT_TRUE(PathResolver::isCapioDir(capio_dir));
    EXPECT_FALSE(PathResolver::isCapioDir(capio_dir / "f"));
    EXPECT_TRUE(PathResolver::isCapioPath(capio_dir / "f"));
    EXPECT_FALSE(PathResolver::isCapioPath(capio_dir.parent_path()));
    EXPECT_EQ(PathResolver::virtualPath(capio_dir), "/");
    EXPECT_EQ(PathResolver::virtualPath(capio_dir / "d" / "f"), "/d/f");
}

TEST_F(PathResolverTest, APathIsMadeAbsoluteFromTheCurrentDirectory) {
    const std::filesystem::path &capio_dir = PathResolver::capioDir();
    process_state->setCurrentDir(capio_dir);
    EXPECT_EQ(process_state->currentDir(), capio_dir);
    EXPECT_EQ(PathResolver::absolute("d/."), capio_dir / "d");
    EXPECT_EQ(PathResolver::absolute(capio_dir / "d/x/.."), capio_dir / "d");
    EXPECT_EQ(PathResolver::dirPath(AT_FDCWD), capio_dir);
}

TEST_F(PathResolverTest, OnlyADescriptorOfADirectoryHasADirectoryPath) {
    const int root = open("/", O_RDONLY | O_DIRECTORY);
    ASSERT_NE(root, -1);
    EXPECT_EQ(PathResolver::dirPath(root), "/");
    fd_table->add(root, "/capio/d", 0, 0, O_RDONLY, false); // the path of the table comes first
    EXPECT_EQ(PathResolver::dirPath(root), "/capio/d");
    fd_table->remove(root);
    close(root);
    EXPECT_TRUE(PathResolver::dirPath(root).empty()); // closed

    const int file = open("/dev/null", O_RDONLY);
    ASSERT_NE(file, -1);
    EXPECT_TRUE(PathResolver::dirPath(file).empty());
    close(file);
}

TEST_F(PathResolverTest, ARelativePathIsNotInsideAnAbsoluteOne) {
    EXPECT_FALSE(PathResolver::isPrefix("/capio", "capio"));
}

TEST_F(PathResolverTest, RecognisesCapioPathsReachedThroughSymlinks) {
    const std::filesystem::path &capio_dir = PathResolver::capioDir();
    const std::filesystem::path inside_dir = capio_dir / "sym_inside";
    const std::string name                 = "capio_sym_test_" + std::to_string(getpid());
    std::filesystem::path parent           = std::filesystem::temp_directory_path();
    if (PathResolver::isCapioPath(parent / name)) {
        parent = "/var/tmp";
    }
    if (PathResolver::isCapioPath(parent / name)) {
        parent = "/dev/shm";
    }
    if (PathResolver::isCapioPath(parent / name)) {
        GTEST_SKIP() << "No writable temporary directory outside CAPIO_DIR";
    }
    const std::filesystem::path base           = parent / name;
    const std::filesystem::path link_to_capio  = base / "to_capio";
    const std::filesystem::path link_to_inside = base / "to_inside";

    std::filesystem::remove_all(base);
    ASSERT_TRUE(std::filesystem::create_directories(base));
    ASSERT_EQ(mkdir(inside_dir.c_str(), S_IRWXU), 0);
    ASSERT_EQ(symlink(capio_dir.c_str(), link_to_capio.c_str()), 0);
    ASSERT_EQ(symlink(inside_dir.c_str(), link_to_inside.c_str()), 0);

    // Symlink directly to CAPIO_DIR, with a non-existent file inside it.
    EXPECT_EQ(PathResolver::posixRealpath(link_to_capio / "new_file"), capio_dir / "new_file");
    // Symlink to a directory inside CAPIO_DIR.
    EXPECT_EQ(PathResolver::posixRealpath(link_to_inside / "new_file"), inside_dir / "new_file");
    // ".." after a symlink that lands inside CAPIO_DIR.
    EXPECT_EQ(PathResolver::posixRealpath(link_to_inside / ".." / "other"), capio_dir / "other");
    // Relative path reaching CAPIO_DIR through a symlink.
    process_state->setCurrentDir(base);
    EXPECT_EQ(PathResolver::posixRealpath("to_capio/rel_new"), capio_dir / "rel_new");

    std::filesystem::remove_all(base);
    EXPECT_EQ(rmdir(inside_dir.c_str()), 0);
}

TEST_F(PathResolverTest, ADescriptorThatTheKernelDoesNotNameHasNoDirectoryPath) {
    const int root = open("/", O_RDONLY | O_DIRECTORY);
    ASSERT_NE(root, -1);
    {
        MockSyscalls system_calls;
        system_calls.results[SYS_readlinkat] = -ENOENT;
        EXPECT_TRUE(PathResolver::dirPath(root).empty());
    }
    close(root);
}

/*
 * CAPIO_DIR is read once in a process: each of these runs in a child that executes the test program
 * again, with another CAPIO_DIR.
 */
class CapioDirDeathTest : public testing::Test {
  protected:
    std::string previous;

    void SetUp() override {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        previous = std::getenv("CAPIO_DIR");
    }

    void TearDown() override { setenv("CAPIO_DIR", previous.c_str(), 1); }
};

TEST_F(CapioDirDeathTest, ADirectoryThatDoesNotExistIsMadeAbsolute) {
    setenv("CAPIO_DIR", "missing_capio_dir/./", 1);
    const auto expected = std::filesystem::current_path() / "missing_capio_dir";
    EXPECT_EXIT(exitChild(PathResolver::capioDir() == expected ? 0 : 1), testing::ExitedWithCode(0),
                "");
}

TEST_F(CapioDirDeathTest, AForbiddenDirectoryIsRefused) {
    setenv("CAPIO_DIR", "/proc/missing_capio_dir", 1);
    EXPECT_EXIT(
        {
            try {
                PathResolver::capioDir();
            } catch (const std::runtime_error &) {
                exitChild(0);
            }
            exitChild(1);
        },
        testing::ExitedWithCode(0), "");
}

#endif // CAPIO_TEST_UNIT_POSIX_PATH_RESOLVER_HPP
