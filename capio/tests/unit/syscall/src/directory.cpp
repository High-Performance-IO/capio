#include <gtest/gtest.h>

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <filesystem>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "helpers.hpp"

TEST(SystemCallTest, TestDirectoryCreateReopenClose) {
    constexpr const char *PATHNAME = "test";
    EXPECT_NE(mkdir(PATHNAME, S_IRWXU), -1);
    EXPECT_EQ(access(PATHNAME, F_OK), 0);
    int flags = O_RDONLY | O_DIRECTORY;
    int fd    = open(PATHNAME, flags, S_IRUSR | S_IWUSR);
    EXPECT_NE(fd, -1);
    EXPECT_NE(close(fd), -1);
    fd = open(PATHNAME, flags, S_IRUSR | S_IWUSR);
    EXPECT_NE(fd, -1);
    EXPECT_NE(close(fd), -1);
    EXPECT_NE(rmdir(PATHNAME), -1);
    EXPECT_NE(access(PATHNAME, F_OK), 0);
}

TEST(SystemCallTest, TestDirectoryCreateReopenCloseWithMkdiratAtFdcwd) {
    constexpr const char *PATHNAME = "test";
    EXPECT_NE(mkdirat(AT_FDCWD, PATHNAME, S_IRWXU), -1);
    EXPECT_EQ(faccessat(AT_FDCWD, PATHNAME, F_OK, 0), 0);
    int flags = O_RDONLY | O_DIRECTORY;
    int fd    = openat(AT_FDCWD, PATHNAME, flags, S_IRUSR | S_IWUSR);
    EXPECT_NE(fd, -1);
    EXPECT_NE(close(fd), -1);
    fd = openat(AT_FDCWD, PATHNAME, flags, S_IRUSR | S_IWUSR);
    EXPECT_NE(fd, -1);
    EXPECT_NE(close(fd), -1);
    EXPECT_NE(unlinkat(AT_FDCWD, PATHNAME, AT_REMOVEDIR), -1);
    EXPECT_NE(faccessat(AT_FDCWD, PATHNAME, F_OK, 0), 0);
}

TEST(SystemCallTest, TestRmdirReturnsZero) {
    EXPECT_EQ(mkdir("rmdir_parent", S_IRWXU), 0);
    EXPECT_EQ(mkdir("rmdir_parent/sub", S_IRWXU), 0);
    EXPECT_EQ(rmdir("rmdir_parent/sub"), 0);
    EXPECT_EQ(rmdir("rmdir_parent"), 0);
    EXPECT_NE(access("rmdir_parent", F_OK), 0);
}

TEST(SystemCallTest, TestUnlinkatRemovedirReturnsZero) {
    EXPECT_EQ(mkdir("unlinkat_parent", S_IRWXU), 0);
    EXPECT_EQ(mkdir("unlinkat_parent/sub", S_IRWXU), 0);
    EXPECT_EQ(unlinkat(AT_FDCWD, "unlinkat_parent/sub", AT_REMOVEDIR), 0);
    EXPECT_EQ(unlinkat(AT_FDCWD, "unlinkat_parent", AT_REMOVEDIR), 0);
    EXPECT_NE(access("unlinkat_parent", F_OK), 0);
}

TEST(SystemCallTest, TestRmdirOfAMissingDirectoryFailsWithEnoent) {
    errno = 0;
    EXPECT_EQ(rmdir("rmdir_missing"), -1);
    EXPECT_EQ(errno, ENOENT);
}

TEST(SystemCallTest, TestUnlinkatRemovedirOfAMissingDirectoryFailsWithEnoent) {
    errno = 0;
    EXPECT_EQ(unlinkat(AT_FDCWD, "unlinkat_missing", AT_REMOVEDIR), -1);
    EXPECT_EQ(errno, ENOENT);
}

TEST(SystemCallTest, TestMkdirFailsIfDirectoryAlreadyExists) {
    constexpr const char *PATHNAME = "test";
    EXPECT_NE(mkdir(PATHNAME, S_IRWXU), -1);
    EXPECT_EQ(faccessat(AT_FDCWD, PATHNAME, F_OK, 0), 0);
    EXPECT_EQ(mkdir(PATHNAME, S_IRWXU), -1);
    EXPECT_EQ(errno, EEXIST);
    EXPECT_NE(rmdir(PATHNAME), -1);
    EXPECT_NE(faccessat(AT_FDCWD, PATHNAME, F_OK, 0), 0);
}

TEST(SystemCallTest, TestDirectoryCreateReopenCloseInDifferentDirectoryWithOpenatAbsolutePath) {
    const auto path_fs = std::filesystem::path(std::getenv("PWD")) / std::filesystem::path("test");
    const char *PATHNAME = path_fs.c_str();
    EXPECT_NE(mkdirat(0, PATHNAME, S_IRWXU), -1);
    EXPECT_EQ(faccessat(0, PATHNAME, F_OK, 0), 0);
    int flags = O_RDONLY | O_DIRECTORY;
    int fd    = openat(0, PATHNAME, flags, S_IRUSR | S_IWUSR);
    EXPECT_NE(fd, -1);
    EXPECT_NE(close(fd), -1);
    fd = openat(0, PATHNAME, flags, S_IRUSR | S_IWUSR);
    EXPECT_NE(fd, -1);
    EXPECT_NE(close(fd), -1);
    EXPECT_NE(unlinkat(0, PATHNAME, AT_REMOVEDIR), -1);
    EXPECT_NE(faccessat(0, PATHNAME, F_OK, 0), 0);
}

TEST(SystemCallTest, TestDirectoryCreateReopenCloseInDifferentDirectoryWithMkdiratDirfd) {
    constexpr const char *PATHNAME = "test";
    const char *DIRPATH            = std::getenv("PWD");
    int flags                      = O_RDONLY | O_DIRECTORY;
    int dirfd                      = open(DIRPATH, flags);
    EXPECT_NE(dirfd, -1);
    EXPECT_NE(mkdirat(dirfd, PATHNAME, S_IRWXU), -1);
    EXPECT_EQ(faccessat(dirfd, PATHNAME, F_OK, 0), 0);
    int fd = openat(dirfd, PATHNAME, flags, S_IRUSR | S_IWUSR);
    EXPECT_NE(fd, -1);
    EXPECT_NE(close(fd), -1);
    fd = openat(dirfd, PATHNAME, flags, S_IRUSR | S_IWUSR);
    EXPECT_NE(fd, -1);
    EXPECT_NE(close(fd), -1);
    EXPECT_NE(unlinkat(dirfd, PATHNAME, AT_REMOVEDIR), -1);
    EXPECT_NE(faccessat(dirfd, PATHNAME, F_OK, 0), 0);
    EXPECT_NE(close(dirfd), -1);
}

TEST(SystemCallTest, TestGetcwd) {
    auto expected_path = std::string(std::getenv("PWD"));
    char obtained_path[PATH_MAX];
    EXPECT_NE(getcwd(obtained_path, PATH_MAX), nullptr);
    EXPECT_EQ(expected_path, std::string(obtained_path));
}

TEST(SystemCallTest, TestGetcwdWithPathLongerThanSize) {
    auto expected_path = std::string(std::getenv("PWD"));
    EXPECT_GT(expected_path.size(), 1);
    char obtained_path[1];
    EXPECT_EQ(getcwd(obtained_path, 1), nullptr);
    EXPECT_EQ(errno, ERANGE);
}

#ifdef SYS_getdents // the call before getdents64, which some architectures lack
TEST(SystemCallTest, TestGetdentsListsACapioDirectory) {
    ASSERT_EQ(mkdir("getdents_dir", S_IRWXU), 0);
    write_file("getdents_dir/file", "AB");
    const int fd = open("getdents_dir", O_RDONLY | O_DIRECTORY);
    ASSERT_NE(fd, -1);
    char buffer[1024];
    EXPECT_GT(syscall(SYS_getdents, fd, buffer, sizeof(buffer)), 0);
    EXPECT_EQ(close(fd), 0);
    EXPECT_EQ(unlink("getdents_dir/file"), 0);
    EXPECT_EQ(rmdir("getdents_dir"), 0);
}
#endif

// The parent still knows the directory that its child has removed. Disabled: the server has no such
// directory any more, and exits with an error instead of answering, so the client waits forever.
TEST(SystemCallTest, DISABLED_TestRmdirOfADirectoryRemovedByAnotherProcessFailsWithEnoent) {
    ASSERT_EQ(mkdir("rmdir_by_child", S_IRWXU), 0);
    EXPECT_EQ(run_in_child([] { return rmdir("rmdir_by_child") == 0 ? 0 : 1; }), 0);
    EXPECT_EQ(rmdir("rmdir_by_child"), -1);
    EXPECT_EQ(errno, ENOENT);
}

TEST(SystemCallTest, TestChdirAndFchdirFailuresOutsideCapioDir) {
    EXPECT_EQ(chdir("/aNonExistingFile"), -1);
    EXPECT_EQ(errno, ENOENT);
    const int fd = open("/proc/self/status", O_RDONLY);
    ASSERT_NE(fd, -1);
    EXPECT_EQ(fchdir(fd), -1);
    EXPECT_EQ(errno, ENOTDIR);
    EXPECT_EQ(close(fd), 0);
}

// The kernel has no path for a removed directory: the current directory of CAPIO stays as it was
TEST(SystemCallTest, TestFchdirIntoARemovedDirectory) {
    char before[PATH_MAX];
    ASSERT_NE(getcwd(before, sizeof(before)), nullptr);
    char removed[] = "/tmp/capio_fchdir_XXXXXX";
    ASSERT_NE(mkdtemp(removed), nullptr);
    const int fd = open(removed, O_RDONLY | O_DIRECTORY);
    ASSERT_NE(fd, -1);
    ASSERT_EQ(rmdir(removed), 0);

    EXPECT_EQ(fchdir(fd), 0);
    EXPECT_EQ(chdir(before), 0);
    EXPECT_EQ(close(fd), 0);
}
