#ifndef CAPIO_TEST_UNIT_POSIX_PROCESS_STATE_HPP
#define CAPIO_TEST_UNIT_POSIX_PROCESS_STATE_HPP

#include <gtest/gtest.h>

#include <filesystem>

#include <fcntl.h>

#include <string>

#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "calf/SyscallLogger.h"

#include "utils/process_state.hpp"

class ProcessStateTest : public testing::Test {
  protected:
    static void SetUpTestSuite() { new ProcessState(); }

    static void TearDownTestSuite() { delete process_state; }
};

// CAPIO registers a directory as mkdir names it, without "." or a trailing slash, as realpath
// would: every other spelling of the same path must reach the same entry.
TEST_F(ProcessStateTest, TestNormalPathDropsDotsAndTrailingSlashes) {
    EXPECT_EQ(ProcessState::normalPath("/capio/d/."), "/capio/d");
    EXPECT_EQ(ProcessState::normalPath("/capio/d/"), "/capio/d");
    EXPECT_EQ(ProcessState::normalPath("/capio/d//"), "/capio/d");
    EXPECT_EQ(ProcessState::normalPath("/capio/d/x/.."), "/capio/d");
    EXPECT_EQ(ProcessState::normalPath("/capio/./d"), "/capio/d");
    EXPECT_EQ(ProcessState::normalPath("/"), "/");
}

TEST(IsPrefixTest, APathIsInsideItselfAndItsParents) {
    EXPECT_TRUE(ProcessState::isPrefix("/capio", "/capio"));
    EXPECT_TRUE(ProcessState::isPrefix("/capio", "/capio/f"));
    EXPECT_TRUE(ProcessState::isPrefix("/capio", "/capio/d/f"));
    EXPECT_TRUE(ProcessState::isPrefix("/", "/capio"));
}

TEST(IsPrefixTest, ALongerNameIsNotInside) {
    EXPECT_FALSE(ProcessState::isPrefix("/capio", "/capio2"));
    EXPECT_FALSE(ProcessState::isPrefix("/capio", "/capi"));
    EXPECT_FALSE(ProcessState::isPrefix("/capio/d", "/capio"));
    EXPECT_FALSE(ProcessState::isPrefix("/capio", "/other/capio"));
}

// Only a first component ".." leaves the directory: "..f" is a name like any other
TEST(IsPrefixTest, NamesStartingWithTwoDotsAreInside) {
    EXPECT_TRUE(ProcessState::isPrefix("/capio", "/capio/..f"));
    EXPECT_TRUE(ProcessState::isPrefix("/capio", "/capio/..."));
    EXPECT_TRUE(ProcessState::isPrefix("/capio", "/capio/d/..f"));
}

TEST_F(ProcessStateTest, TestAbsolutePathsInCapioDirWhenPathExists) {
    const std::filesystem::path PATHNAME = ProcessState::capioDir() / "test";
    EXPECT_NE(mkdir(PATHNAME.c_str(), S_IRWXU), -1);
    EXPECT_EQ(access(PATHNAME.c_str(), F_OK), 0);
    EXPECT_EQ(process_state->posixRealpath(PATHNAME), PATHNAME);
    EXPECT_NE(rmdir(PATHNAME.c_str()), -1);
    EXPECT_NE(access(PATHNAME.c_str(), F_OK), 0);
}

TEST_F(ProcessStateTest, TestAbsolutePathsInCapioDirWhenPathDoesNotExist) {
    const std::filesystem::path PATHNAME = ProcessState::capioDir() / "test";
    EXPECT_EQ(process_state->posixRealpath(PATHNAME), PATHNAME);
}

TEST_F(ProcessStateTest, TestAbsolutePathsOutsideCapioDirWhenPathExists) {
    const std::filesystem::path PATHNAME = "/tmp/test";
    EXPECT_NE(mkdir(PATHNAME.c_str(), S_IRWXU), -1);
    EXPECT_EQ(access(PATHNAME.c_str(), F_OK), 0);
    EXPECT_EQ(process_state->posixRealpath(PATHNAME), PATHNAME);
    EXPECT_NE(rmdir(PATHNAME.c_str()), -1);
    EXPECT_NE(access(PATHNAME.c_str(), F_OK), 0);
}

TEST_F(ProcessStateTest, TestAbsolutePathOutsideCapioDirWhenPathDoesNotExist) {
    const std::filesystem::path PATHNAME = "/tmp/test";
    EXPECT_EQ(process_state->posixRealpath(PATHNAME), PATHNAME);
}

TEST_F(ProcessStateTest, TestRelativePathsInCapioDirWhenCwdIsCapioDir) {
    const std::filesystem::path &capio_dir = ProcessState::capioDir();
    const std::filesystem::path PATHNAME   = capio_dir / "test";
    process_state->setCurrentDir(capio_dir);
    EXPECT_NE(mkdir(PATHNAME.c_str(), S_IRWXU), -1);
    EXPECT_EQ(access(PATHNAME.c_str(), F_OK), 0);
    EXPECT_EQ(process_state->posixRealpath("test"), PATHNAME);
    EXPECT_NE(rmdir(PATHNAME.c_str()), -1);
    EXPECT_NE(access(PATHNAME.c_str(), F_OK), 0);
}

TEST_F(ProcessStateTest, TestRelativePathsInCapioDirWhenCwdIsParentOfCapioDir) {
    const std::filesystem::path &capio_dir = ProcessState::capioDir();
    const std::filesystem::path PATHNAME   = capio_dir / "test";
    process_state->setCurrentDir(capio_dir.parent_path());
    EXPECT_NE(mkdir(PATHNAME.c_str(), S_IRWXU), -1);
    EXPECT_EQ(access(PATHNAME.c_str(), F_OK), 0);
    EXPECT_EQ(process_state->posixRealpath(capio_dir.filename() / "test"), PATHNAME);
    EXPECT_NE(rmdir(PATHNAME.c_str()), -1);
    EXPECT_NE(access(PATHNAME.c_str(), F_OK), 0);
}

TEST_F(ProcessStateTest, TheObjectIsReachedThroughTheGlobalPointers) {
    ProcessState *const shared       = process_state;
    FileDescriptorTable *const table = fd_table;
    {
        const ProcessState local;
        EXPECT_EQ(process_state, &local);
        EXPECT_NE(fd_table, table);
    }
    EXPECT_EQ(process_state, nullptr);
    EXPECT_EQ(fd_table, nullptr);
    process_state = shared;
    fd_table      = table;
}

TEST_F(ProcessStateTest, APathIsNamedFromCapioDir) {
    const std::filesystem::path &capio_dir = ProcessState::capioDir();
    EXPECT_TRUE(ProcessState::isCapioDir(capio_dir));
    EXPECT_FALSE(ProcessState::isCapioDir(capio_dir / "f"));
    EXPECT_TRUE(ProcessState::isCapioPath(capio_dir / "f"));
    EXPECT_FALSE(ProcessState::isCapioPath(capio_dir.parent_path()));
    EXPECT_EQ(ProcessState::virtualPath(capio_dir), "/");
    EXPECT_EQ(ProcessState::virtualPath(capio_dir / "d" / "f"), "/d/f");
}

TEST_F(ProcessStateTest, APathIsMadeAbsoluteFromTheCurrentDirectory) {
    const std::filesystem::path &capio_dir = ProcessState::capioDir();
    process_state->setCurrentDir(capio_dir);
    EXPECT_EQ(process_state->currentDir(), capio_dir);
    EXPECT_EQ(process_state->absolute("d/."), capio_dir / "d");
    EXPECT_EQ(process_state->absolute(capio_dir / "d/x/.."), capio_dir / "d");
    EXPECT_EQ(process_state->dirPath(AT_FDCWD), capio_dir);
}

TEST_F(ProcessStateTest, ADescriptorHasThePathOfTheTableOrOfTheKernel) {
    constexpr int capio_fd = 1010;
    fd_table->add(capio_fd, "/capio/d", 0, 0, O_RDONLY, false);
    EXPECT_EQ(process_state->dirPath(capio_fd), "/capio/d");
    fd_table->remove(capio_fd);

    const int root = open("/", O_RDONLY | O_DIRECTORY);
    ASSERT_NE(root, -1);
    EXPECT_EQ(process_state->dirPath(root), "/");
    EXPECT_TRUE(ProcessState::isDirectory(root));
    close(root);

    EXPECT_TRUE(process_state->dirPath(-1).empty());
    EXPECT_FALSE(ProcessState::isDirectory(-1)); // not an open descriptor
}

TEST_F(ProcessStateTest, TheUmaskIsAppliedToTheModeOfANewFile) {
    const mode_t previous = syscall(SYS_umask, 0);
    syscall(SYS_umask, previous);
    EXPECT_EQ(process_state->creationMode(0100666), 0666 & ~previous);
    process_state->setUmask(01077);
    EXPECT_EQ(process_state->creationMode(0100666), 0600);
    process_state->setUmask(previous);
}

TEST_F(ProcessStateTest, FlushingADescriptorKeepsItOpen) {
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

#endif // CAPIO_TEST_UNIT_POSIX_PROCESS_STATE_HPP
