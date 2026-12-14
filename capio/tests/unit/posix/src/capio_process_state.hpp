#ifndef CAPIO_TEST_UNIT_POSIX_CAPIO_PROCESS_STATE_HPP
#define CAPIO_TEST_UNIT_POSIX_CAPIO_PROCESS_STATE_HPP

#include <gtest/gtest.h>

#include <filesystem>

#include <fcntl.h>

#include <string>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "calf/SyscallLogger.h"

#include "utils/capio_process_state.hpp"

class CapioProcessStateTest : public testing::Test {
  protected:
    static void SetUpTestSuite() { new CapioProcessState(); }

    static void TearDownTestSuite() { delete process_state; }
};

// CAPIO registers a directory as mkdir names it, without "." or a trailing slash, as realpath
// would: every other spelling of the same path must reach the same entry.
TEST_F(CapioProcessStateTest, TestNormalPathDropsDotsAndTrailingSlashes) {
    EXPECT_EQ(CapioProcessState::normalPath("/capio/d/."), "/capio/d");
    EXPECT_EQ(CapioProcessState::normalPath("/capio/d/"), "/capio/d");
    EXPECT_EQ(CapioProcessState::normalPath("/capio/d//"), "/capio/d");
    EXPECT_EQ(CapioProcessState::normalPath("/capio/d/x/.."), "/capio/d");
    EXPECT_EQ(CapioProcessState::normalPath("/capio/./d"), "/capio/d");
    EXPECT_EQ(CapioProcessState::normalPath("/"), "/");
}

TEST(IsPrefixTest, APathIsInsideItselfAndItsParents) {
    EXPECT_TRUE(CapioProcessState::isPrefix("/capio", "/capio"));
    EXPECT_TRUE(CapioProcessState::isPrefix("/capio", "/capio/f"));
    EXPECT_TRUE(CapioProcessState::isPrefix("/capio", "/capio/d/f"));
    EXPECT_TRUE(CapioProcessState::isPrefix("/", "/capio"));
}

TEST(IsPrefixTest, ALongerNameIsNotInside) {
    EXPECT_FALSE(CapioProcessState::isPrefix("/capio", "/capio2"));
    EXPECT_FALSE(CapioProcessState::isPrefix("/capio", "/capi"));
    EXPECT_FALSE(CapioProcessState::isPrefix("/capio/d", "/capio"));
    EXPECT_FALSE(CapioProcessState::isPrefix("/capio", "/other/capio"));
}

// Only a first component ".." leaves the directory: "..f" is a name like any other
TEST(IsPrefixTest, NamesStartingWithTwoDotsAreInside) {
    EXPECT_TRUE(CapioProcessState::isPrefix("/capio", "/capio/..f"));
    EXPECT_TRUE(CapioProcessState::isPrefix("/capio", "/capio/..."));
    EXPECT_TRUE(CapioProcessState::isPrefix("/capio", "/capio/d/..f"));
}

TEST_F(CapioProcessStateTest, TestAbsolutePathsInCapioDirWhenPathExists) {
    const std::filesystem::path PATHNAME = CapioProcessState::capioDir() / "test";
    EXPECT_NE(mkdir(PATHNAME.c_str(), S_IRWXU), -1);
    EXPECT_EQ(access(PATHNAME.c_str(), F_OK), 0);
    EXPECT_EQ(process_state->posixRealpath(PATHNAME), PATHNAME);
    EXPECT_NE(rmdir(PATHNAME.c_str()), -1);
    EXPECT_NE(access(PATHNAME.c_str(), F_OK), 0);
}

TEST_F(CapioProcessStateTest, TestAbsolutePathsInCapioDirWhenPathDoesNotExist) {
    const std::filesystem::path PATHNAME = CapioProcessState::capioDir() / "test";
    EXPECT_EQ(process_state->posixRealpath(PATHNAME), PATHNAME);
}

TEST_F(CapioProcessStateTest, TestAbsolutePathsOutsideCapioDirWhenPathExists) {
    const std::filesystem::path PATHNAME = "/tmp/test";
    EXPECT_NE(mkdir(PATHNAME.c_str(), S_IRWXU), -1);
    EXPECT_EQ(access(PATHNAME.c_str(), F_OK), 0);
    EXPECT_EQ(process_state->posixRealpath(PATHNAME), PATHNAME);
    EXPECT_NE(rmdir(PATHNAME.c_str()), -1);
    EXPECT_NE(access(PATHNAME.c_str(), F_OK), 0);
}

TEST_F(CapioProcessStateTest, TestAbsolutePathOutsideCapioDirWhenPathDoesNotExist) {
    const std::filesystem::path PATHNAME = "/tmp/test";
    EXPECT_EQ(process_state->posixRealpath(PATHNAME), PATHNAME);
}

TEST_F(CapioProcessStateTest, TestRelativePathsInCapioDirWhenCwdIsCapioDir) {
    const std::filesystem::path &capio_dir = CapioProcessState::capioDir();
    const std::filesystem::path PATHNAME   = capio_dir / "test";
    process_state->setCurrentDir(capio_dir);
    EXPECT_NE(mkdir(PATHNAME.c_str(), S_IRWXU), -1);
    EXPECT_EQ(access(PATHNAME.c_str(), F_OK), 0);
    EXPECT_EQ(process_state->posixRealpath("test"), PATHNAME);
    EXPECT_NE(rmdir(PATHNAME.c_str()), -1);
    EXPECT_NE(access(PATHNAME.c_str(), F_OK), 0);
}

TEST_F(CapioProcessStateTest, TestRelativePathsInCapioDirWhenCwdIsParentOfCapioDir) {
    const std::filesystem::path &capio_dir = CapioProcessState::capioDir();
    const std::filesystem::path PATHNAME   = capio_dir / "test";
    process_state->setCurrentDir(capio_dir.parent_path());
    EXPECT_NE(mkdir(PATHNAME.c_str(), S_IRWXU), -1);
    EXPECT_EQ(access(PATHNAME.c_str(), F_OK), 0);
    EXPECT_EQ(process_state->posixRealpath(capio_dir.filename() / "test"), PATHNAME);
    EXPECT_NE(rmdir(PATHNAME.c_str()), -1);
    EXPECT_NE(access(PATHNAME.c_str(), F_OK), 0);
}

TEST_F(CapioProcessStateTest, TheObjectIsReachedThroughTheGlobalPointers) {
    CapioProcessState *const shared  = process_state;
    FileDescriptorTable *const table = fd_table;
    {
        const CapioProcessState local;
        EXPECT_EQ(process_state, &local);
        EXPECT_NE(fd_table, table);
    }
    EXPECT_EQ(process_state, nullptr);
    EXPECT_EQ(fd_table, nullptr);
    process_state = shared;
    fd_table      = table;
}

TEST_F(CapioProcessStateTest, APathIsNamedFromCapioDir) {
    const std::filesystem::path &capio_dir = CapioProcessState::capioDir();
    EXPECT_TRUE(CapioProcessState::isCapioDir(capio_dir));
    EXPECT_FALSE(CapioProcessState::isCapioDir(capio_dir / "f"));
    EXPECT_TRUE(CapioProcessState::isCapioPath(capio_dir / "f"));
    EXPECT_FALSE(CapioProcessState::isCapioPath(capio_dir.parent_path()));
    EXPECT_EQ(CapioProcessState::virtualPath(capio_dir), "/");
    EXPECT_EQ(CapioProcessState::virtualPath(capio_dir / "d" / "f"), "/d/f");
}

TEST_F(CapioProcessStateTest, APathIsMadeAbsoluteFromTheCurrentDirectory) {
    const std::filesystem::path &capio_dir = CapioProcessState::capioDir();
    process_state->setCurrentDir(capio_dir);
    EXPECT_EQ(process_state->currentDir(), capio_dir);
    EXPECT_EQ(process_state->absolute("d/."), capio_dir / "d");
    EXPECT_EQ(process_state->absolute(capio_dir / "d/x/.."), capio_dir / "d");
    EXPECT_EQ(process_state->dirPath(AT_FDCWD), capio_dir);
}

TEST_F(CapioProcessStateTest, ADescriptorHasThePathOfTheTableOrOfTheKernel) {
    constexpr int capio_fd = 1010;
    fd_table->add(capio_fd, "/capio/d", 0, 0, O_RDONLY, false);
    EXPECT_EQ(process_state->dirPath(capio_fd), "/capio/d");
    fd_table->remove(capio_fd);

    const int root = open("/", O_RDONLY | O_DIRECTORY);
    ASSERT_NE(root, -1);
    EXPECT_EQ(process_state->dirPath(root), "/");
    EXPECT_TRUE(CapioProcessState::isDirectory(root));
    close(root);

    EXPECT_TRUE(process_state->dirPath(-1).empty());
    EXPECT_FALSE(CapioProcessState::isDirectory(-1)); // not an open descriptor
}

TEST_F(CapioProcessStateTest, TheUmaskIsAppliedToTheModeOfANewFile) {
    const mode_t previous = syscall(SYS_umask, 0);
    syscall(SYS_umask, previous);
    EXPECT_EQ(process_state->creationMode(0100666), 0666 & ~previous);
    process_state->setUmask(01077);
    EXPECT_EQ(process_state->creationMode(0100666), 0600);
    process_state->setUmask(previous);
}

TEST_F(CapioProcessStateTest, FlushingADescriptorKeepsItOpen) {
    const std::filesystem::path file =
        std::filesystem::temp_directory_path() / ("capio_state_" + std::to_string(getpid()));
    const int fd = open(file.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0600);
    ASSERT_NE(fd, -1);
    fd_table->add(fd, file, 0, 0, O_WRONLY, false);
    EXPECT_EQ(process_state->flushFd(fd), 0);
    EXPECT_NE(fcntl(fd, F_GETFD), -1);
    fd_table->setFlags(fd, O_RDONLY);
    EXPECT_EQ(process_state->flushFd(fd), 0);
    fd_table->remove(fd);
    close(fd);
    std::filesystem::remove(file);
}

#endif // CAPIO_TEST_UNIT_POSIX_CAPIO_PROCESS_STATE_HPP
