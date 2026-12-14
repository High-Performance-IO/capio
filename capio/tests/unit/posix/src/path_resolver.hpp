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

#include "utils/path_resolver.hpp"
#include "utils/process_state.hpp"

class PathResolverTest : public testing::Test {
  protected:
    static void SetUpTestSuite() { process_state = new ProcessState(); }

    static void TearDownTestSuite() { delete process_state; }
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

#endif // CAPIO_TEST_UNIT_POSIX_PATH_RESOLVER_HPP
