#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <numeric>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/uio.h>
#include <unistd.h>

namespace {

// Each chunk is larger than a cache line of CAPIO (256KB), and not a multiple of it
constexpr size_t CHUNK_ELEMENTS = 100000;
constexpr int CHUNKS = 4, FILES = 3;

std::string file_name(const int file) { return "bulk_io_" + std::to_string(file) + ".dat"; }

/// @brief The data of chunk @p chunk of file @p file: different for each of them
std::vector<int> chunk_data(const int file, const int chunk) {
    std::vector<int> data(CHUNK_ELEMENTS);
    std::iota(data.begin(), data.end(), static_cast<int>((file * CHUNKS + chunk) * CHUNK_ELEMENTS));
    return data;
}

} // namespace

TEST(SystemCallTest, TestSeveralFilesWrittenAndReadInLargeChunks) {
    constexpr size_t CHUNK_BYTES = CHUNK_ELEMENTS * sizeof(int);

    for (int file = 0; file < FILES; ++file) {
        const int fd = open(file_name(file).c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0644);
        ASSERT_NE(fd, -1);
        for (int chunk = 0; chunk < CHUNKS; ++chunk) {
            const auto data   = chunk_data(file, chunk);
            const auto *bytes = reinterpret_cast<const char *>(data.data());
            for (size_t done = 0; done < CHUNK_BYTES;) {
                const ssize_t written = write(fd, bytes + done, CHUNK_BYTES - done);
                ASSERT_GT(written, 0);
                done += written;
            }
        }
        EXPECT_EQ(close(fd), 0);
    }

    for (int file = 0; file < FILES; ++file) {
        const int fd = open(file_name(file).c_str(), O_RDONLY);
        ASSERT_NE(fd, -1);
        for (int chunk = 0; chunk < CHUNKS; ++chunk) {
            std::vector<int> data(CHUNK_ELEMENTS);
            auto *bytes = reinterpret_cast<char *>(data.data());
            for (size_t done = 0; done < CHUNK_BYTES;) {
                const ssize_t bytes_read = read(fd, bytes + done, CHUNK_BYTES - done);
                ASSERT_GT(bytes_read, 0);
                done += bytes_read;
            }
            EXPECT_TRUE(data == chunk_data(file, chunk)) << "file " << file << ", chunk " << chunk;
        }
        char past_the_end;
        EXPECT_EQ(read(fd, &past_the_end, 1), 0);
        EXPECT_EQ(close(fd), 0);
        EXPECT_EQ(unlink(file_name(file).c_str()), 0);
    }
}

TEST(SystemCallTest, TestSeveralFilesWrittenAndReadWithStdio) {
    for (int file = 0; file < FILES; ++file) {
        FILE *stream = fopen(file_name(file).c_str(), "wb");
        ASSERT_NE(stream, nullptr);
        for (int chunk = 0; chunk < CHUNKS; ++chunk) {
            const auto data = chunk_data(file, chunk);
            ASSERT_EQ(fwrite(data.data(), sizeof(int), data.size(), stream), data.size());
        }
        EXPECT_EQ(fclose(stream), 0);
    }

    for (int file = 0; file < FILES; ++file) {
        FILE *stream = fopen(file_name(file).c_str(), "rb");
        ASSERT_NE(stream, nullptr);
        for (int chunk = 0; chunk < CHUNKS; ++chunk) {
            std::vector<int> data(CHUNK_ELEMENTS);
            ASSERT_EQ(fread(data.data(), sizeof(int), data.size(), stream), data.size());
            EXPECT_TRUE(data == chunk_data(file, chunk)) << "file " << file << ", chunk " << chunk;
        }
        EXPECT_EQ(fgetc(stream), EOF);
        EXPECT_NE(feof(stream), 0);
        EXPECT_EQ(fclose(stream), 0);
        EXPECT_EQ(unlink(file_name(file).c_str()), 0);
    }
}

TEST(SystemCallTest, TestLargeReadAfterASmallOneStaysInItsBuffer) {
    // The small read leaves data in the read cache, which the large one starts with: the rest,
    // more than a cache line, comes from the server
    constexpr const char *PATHNAME = "bulk_io_guard.dat";
    constexpr size_t SMALL = 100, LARGE = 600000, GUARD = 512 * 1024;
    constexpr char UNTOUCHED = 0x5a;

    std::vector<char> data(SMALL + LARGE + GUARD);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<char>(i % 251);
    }
    int fd = open(PATHNAME, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    ASSERT_NE(fd, -1);
    ASSERT_EQ(write(fd, data.data(), data.size()), static_cast<ssize_t>(data.size()));
    EXPECT_EQ(close(fd), 0);

    fd = open(PATHNAME, O_RDONLY);
    ASSERT_NE(fd, -1);
    std::vector<char> small(SMALL), large(LARGE + GUARD, UNTOUCHED);
    ASSERT_EQ(read(fd, small.data(), SMALL), static_cast<ssize_t>(SMALL));
    ASSERT_EQ(read(fd, large.data(), LARGE), static_cast<ssize_t>(LARGE));

    EXPECT_TRUE(std::equal(small.begin(), small.end(), data.begin()));
    EXPECT_TRUE(std::equal(large.begin(), large.begin() + LARGE, data.begin() + SMALL));
    EXPECT_EQ(std::count(large.begin() + LARGE, large.end(), UNTOUCHED),
              static_cast<std::ptrdiff_t>(GUARD));
    EXPECT_EQ(lseek(fd, 0, SEEK_CUR), static_cast<off_t>(SMALL + LARGE));

    EXPECT_EQ(close(fd), 0);
    EXPECT_EQ(unlink(PATHNAME), 0);
}

TEST(SystemCallTest, TestReadvOfADescriptorThatIsNotCapios) {
    int pipe_fd[2];
    ASSERT_EQ(pipe(pipe_fd), 0);
    ASSERT_EQ(write(pipe_fd[1], "abcd", 4), 4);
    char first[2], second[2];
    const struct iovec iov[2] = {{first, sizeof(first)}, {second, sizeof(second)}};
    EXPECT_EQ(readv(pipe_fd[0], iov, 2), 4);
    EXPECT_EQ(std::string(first, 2) + std::string(second, 2), "abcd");
    EXPECT_EQ(close(pipe_fd[0]), 0);
    EXPECT_EQ(close(pipe_fd[1]), 0);
}
