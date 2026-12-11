#include <gtest/gtest.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "helpers.hpp"

/*
 * The permissions and the owner of a file: set when it is created, changed by chmod and chown, and
 * reported by stat.
 */

namespace {
mode_t permissions(const char *path) {
    struct stat info{};
    EXPECT_EQ(stat(path, &info), 0) << path;
    return info.st_mode & 07777;
}
} // namespace

TEST(AttributesTest, AFileIsCreatedWithItsModeLessTheUmask) {
    const mode_t previous = umask(027);
    const int fd          = open("attributes_new", O_CREAT | O_EXCL | O_WRONLY, 0777);
    ASSERT_NE(fd, -1);
    EXPECT_EQ(close(fd), 0);
    EXPECT_EQ(mkdir("attributes_dir", 0777), 0);
    umask(previous);

    EXPECT_EQ(permissions("attributes_new"), 0750);
    EXPECT_EQ(permissions("attributes_dir"), 0750);

    // Opening it again, even with O_CREAT, does not change it
    const int again = open("attributes_new", O_CREAT | O_WRONLY, 0600);
    ASSERT_NE(again, -1);
    EXPECT_EQ(close(again), 0);
    EXPECT_EQ(permissions("attributes_new"), 0750);

    EXPECT_EQ(unlink("attributes_new"), 0);
    EXPECT_EQ(rmdir("attributes_dir"), 0);
}

TEST(AttributesTest, ChmodChangesWhatStatReports) {
    write_file("attributes_chmod", "data");
    EXPECT_EQ(chmod("attributes_chmod", 0700), 0);
    EXPECT_EQ(permissions("attributes_chmod"), 0700);
    EXPECT_EQ(fchmodat(AT_FDCWD, "attributes_chmod", 0640, 0), 0);
    EXPECT_EQ(permissions("attributes_chmod"), 0640);

    const int fd = open("attributes_chmod", O_RDONLY);
    ASSERT_NE(fd, -1);
    EXPECT_EQ(fchmod(fd, 0604), 0);
    struct stat info{};
    EXPECT_EQ(fstat(fd, &info), 0);
    EXPECT_EQ(info.st_mode, static_cast<mode_t>(S_IFREG | 0604));
    EXPECT_EQ(close(fd), 0);

    // The new name keeps them
    EXPECT_EQ(rename("attributes_chmod", "attributes_renamed"), 0);
    EXPECT_EQ(permissions("attributes_renamed"), 0604);
    EXPECT_EQ(unlink("attributes_renamed"), 0);
}

TEST(AttributesTest, ChownKeepsTheOwner) {
    write_file("attributes_chown", "data");
    struct stat info{};
    EXPECT_EQ(chown("attributes_chown", getuid(), getgid()), 0);
    EXPECT_EQ(chown("attributes_chown", -1, -1), 0);
    EXPECT_EQ(stat("attributes_chown", &info), 0);
    EXPECT_EQ(info.st_uid, getuid());
    EXPECT_EQ(info.st_gid, getgid());
    // Only the memory variant lets any user give a file away: the kernel asks for privileges
    if (memory_variant()) {
        EXPECT_EQ(chown("attributes_chown", getuid() + 1, -1), 0);
        EXPECT_EQ(stat("attributes_chown", &info), 0);
        EXPECT_EQ(info.st_uid, getuid() + 1);
        EXPECT_EQ(info.st_gid, getgid());
    }
    EXPECT_EQ(unlink("attributes_chown"), 0);
}

TEST(AttributesTest, StatReportsWhenAFileWasCreatedAndModified) {
    // The file system stamps files with a clock that may lag by a few milliseconds
    const time_t before = time(nullptr) - 1;
    write_file("attributes_times", "data");
    struct stat created{};
    ASSERT_EQ(stat("attributes_times", &created), 0);
    EXPECT_GE(created.st_mtime, before);
    EXPECT_LE(created.st_mtime, time(nullptr) + 1);
    EXPECT_GE(created.st_ctime, before);

    usleep(50000);
    const int fd = open("attributes_times", O_WRONLY | O_APPEND);
    ASSERT_NE(fd, -1);
    EXPECT_EQ(write(fd, "more", 4), 4);
    EXPECT_EQ(close(fd), 0);
    struct stat modified{};
    ASSERT_EQ(stat("attributes_times", &modified), 0);
    EXPECT_TRUE(modified.st_mtim.tv_sec > created.st_mtim.tv_sec ||
                (modified.st_mtim.tv_sec == created.st_mtim.tv_sec &&
                 modified.st_mtim.tv_nsec > created.st_mtim.tv_nsec));

    struct statx extended{};
    ASSERT_EQ(statx(AT_FDCWD, "attributes_times", 0, STATX_BASIC_STATS | STATX_BTIME, &extended),
              0);
    if (extended.stx_mask & STATX_BTIME) {
        EXPECT_GE(extended.stx_btime.tv_sec, before);
        EXPECT_LE(extended.stx_btime.tv_sec, created.st_mtime + 1);
    }
    EXPECT_EQ(unlink("attributes_times"), 0);
}
