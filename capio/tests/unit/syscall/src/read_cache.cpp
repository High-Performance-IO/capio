#include <gtest/gtest.h>

#include <string>
#include <vector>

#include <csignal>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "helpers.hpp"

/*
 * The memory variant prefetches what it reads, a line for each of several descriptors. These tests
 * check that a read returns the right bytes, whatever was read through other descriptors before.
 */

namespace {
/// @brief @p size bytes that differ from file to file and from offset to offset
std::string content(const int file, const size_t size) {
    std::string data(size, '\0');
    for (size_t i = 0; i < size; ++i) {
        data[i] = static_cast<char>('A' + (file * 7 + i + i / 251) % 53);
    }
    return data;
}

std::string name(const int file) { return "read_cache_" + std::to_string(file); }

/// @brief The next @p count bytes of @p fd, or fewer at the end of the file
std::string next(const int fd, const size_t count) {
    std::string data(count, '\0');
    size_t done = 0;
    while (done < count) {
        const ssize_t got = read(fd, data.data() + done, count - done);
        if (got <= 0) {
            break;
        }
        done += got;
    }
    data.resize(done);
    return data;
}

int open_new_file(const int file, const size_t size) {
    write_file(name(file).c_str(), content(file, size));
    return open(name(file).c_str(), O_RDONLY);
}
} // namespace

// More files than the cache has lines, read in turn
TEST(ReadCacheTest, FilesReadInTurn) {
    constexpr int FILES   = 12;
    constexpr size_t SIZE = 600 * 1024, CHUNK = 7000;

    std::vector<int> fds;
    for (int file = 0; file < FILES; ++file) {
        fds.push_back(open_new_file(file, SIZE));
        ASSERT_NE(fds.back(), -1);
    }
    for (size_t offset = 0; offset < SIZE; offset += CHUNK) {
        for (int file = 0; file < FILES; ++file) {
            ASSERT_EQ(next(fds[file], CHUNK), content(file, SIZE).substr(offset, CHUNK))
                << "file " << file << ", offset " << offset;
        }
    }
    for (int file = 0; file < FILES; ++file) {
        EXPECT_EQ(close(fds[file]), 0);
        EXPECT_EQ(unlink(name(file).c_str()), 0);
    }
}

// A read much bigger than a line reuses every slot of the queue, the one of the first file too
TEST(ReadCacheTest, ALargeReadOfAnotherFileInBetween) {
    constexpr size_t SMALL = 1000, LARGE = 8 * 1024 * 1024;
    const int first  = open_new_file(0, 10 * SMALL);
    const int second = open_new_file(1, LARGE);
    ASSERT_NE(first, -1);
    ASSERT_NE(second, -1);

    EXPECT_EQ(next(first, SMALL), content(0, 10 * SMALL).substr(0, SMALL));
    EXPECT_TRUE(next(second, LARGE) == content(1, LARGE));
    EXPECT_EQ(next(first, SMALL), content(0, 10 * SMALL).substr(SMALL, SMALL));

    for (const int fd : {first, second}) {
        EXPECT_EQ(close(fd), 0);
    }
    EXPECT_EQ(unlink(name(0).c_str()), 0);
    EXPECT_EQ(unlink(name(1).c_str()), 0);
}

TEST(ReadCacheTest, CopiesOfADescriptorShareTheOffset) {
    const int fd = open_new_file(0, 100);
    ASSERT_NE(fd, -1);
    const int copy = dup(fd);
    ASSERT_NE(copy, -1);

    EXPECT_EQ(next(fd, 10), content(0, 100).substr(0, 10));
    EXPECT_EQ(next(copy, 10), content(0, 100).substr(10, 10));
    EXPECT_EQ(next(fd, 10), content(0, 100).substr(20, 10));
    EXPECT_EQ(lseek(copy, 50, SEEK_SET), 50);
    EXPECT_EQ(next(fd, 10), content(0, 100).substr(50, 10));

    EXPECT_EQ(close(copy), 0);
    EXPECT_EQ(next(fd, 10), content(0, 100).substr(60, 10));
    EXPECT_EQ(close(fd), 0);
    EXPECT_EQ(unlink(name(0).c_str()), 0);
}

TEST(ReadCacheTest, AWriteThroughAnotherDescriptorIsRead) {
    const int reader = open_new_file(0, 100);
    const int other  = open_new_file(1, 100);
    const int writer = open(name(0).c_str(), O_WRONLY);
    ASSERT_NE(reader, -1);
    ASSERT_NE(other, -1);
    ASSERT_NE(writer, -1);

    EXPECT_EQ(next(reader, 10), content(0, 100).substr(0, 10));
    EXPECT_EQ(next(other, 10), content(1, 100).substr(0, 10));
    EXPECT_EQ(lseek(writer, 10, SEEK_SET), 10);
    EXPECT_EQ(write(writer, "0123456789", 10), 10);
    // a read of another file in between, then the data just written
    EXPECT_EQ(next(other, 10), content(1, 100).substr(10, 10));
    EXPECT_EQ(next(reader, 10), "0123456789");

    for (const int fd : {reader, other, writer}) {
        EXPECT_EQ(close(fd), 0);
    }
    EXPECT_EQ(unlink(name(0).c_str()), 0);
    EXPECT_EQ(unlink(name(1).c_str()), 0);
}

TEST(ReadCacheTest, AChildOfForkReadsOnFromTheOffsets) {
    const int first  = open_new_file(0, 100);
    const int second = open_new_file(1, 100);
    ASSERT_NE(first, -1);
    ASSERT_NE(second, -1);
    EXPECT_EQ(next(first, 10), content(0, 100).substr(0, 10));
    EXPECT_EQ(next(second, 10), content(1, 100).substr(0, 10));

    // A clone, as fork() makes, so that the server learns of the child's files. Not fork()
    // itself, which can hang in a process with threads (#303)
    const auto child = static_cast<pid_t>(syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0));
    ASSERT_NE(child, -1);
    if (child == 0) {
        _exit(next(first, 10) == content(0, 100).substr(10, 10) ? 0 : 1);
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    EXPECT_EQ(close(first), 0);
    EXPECT_EQ(close(second), 0);
    EXPECT_EQ(unlink(name(0).c_str()), 0);
    EXPECT_EQ(unlink(name(1).c_str()), 0);
}

TEST(ReadCacheTest, TheProgramAfterAnExecReadsOnFromTheOffsets) {
    write_file("read_cache_exec", "abcdefghij\n");
    write_file("read_cache_exec_other", "0123456789\n");
    const int status = run_in_child([] {
        const int fd    = open("read_cache_exec", O_RDONLY);
        const int other = open("read_cache_exec_other", O_RDONLY);
        char buffer[4];
        if (fd < 0 || other < 0 || read(fd, buffer, 4) != 4 || read(other, buffer, 4) != 4) {
            return 90;
        }
        const std::string command =
            "read -r line <&" + std::to_string(fd) + "; [ \"$line\" = efghij ]";
        execlp("bash", "bash", "--norc", "-c", command.c_str(), nullptr);
        return 91;
    });
    EXPECT_EQ(status, 0);
    EXPECT_EQ(unlink("read_cache_exec"), 0);
    EXPECT_EQ(unlink("read_cache_exec_other"), 0);
}
