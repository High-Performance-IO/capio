#ifndef CAPIO_TEST_UNIT_POSIX_COPY_FILE_RANGE_HPP
#define CAPIO_TEST_UNIT_POSIX_COPY_FILE_RANGE_HPP

#include <gtest/gtest.h>

#include <climits>
#include <csignal>
#include <cstdarg>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <semaphore.h>
#include <string>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "handlers/capio_copy.hpp"

#include "common/env.hpp"
#include "test_cache.hpp"
#include "test_client_requests.hpp"
#include "utils/common.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"
#include "utils/types.hpp"

/*
 * The steps CapioCopy::copyFileRange is built on. Descriptors of the kernel are real files; for
 * CAPIO descriptors there is no server: a test writes in advance the replies the server would send,
 * and reads back the requests the client sent.
 */
class CopyFileRangeHandlerTest : public testing::Test, protected CapioCopy {
  protected:
    // Descriptors CAPIO handles: only entries of the CAPIO descriptor table, never open.
    static constexpr int CAPIO_FD_IN  = 1001;
    static constexpr int CAPIO_FD_OUT = 1002;

    long tid = 0;
    std::filesystem::path directory;
    std::vector<int> kernel_fds;
    sem_t *requests_available = nullptr;

    static void SetUpTestSuite() {
        process_state = new ProcessState();
        fd_table      = &process_state->getFdTable();
    }
    static void TearDownTestSuite() {
        delete process_state;
        process_state = nullptr;
        fd_table      = nullptr;
    }

    void SetUp() override {
        // Each test has its own client, so the shared-memory buffers of a test never hold data
        // left by another one.
        static long next_tid      = 3100;
        tid                       = next_tid++;
        thread_context            = new ThreadContext(tid);
        cache                     = &thread_context->getCache();
        client_requests           = &thread_context->getRequests();
        const std::string channel = get_capio_workflow_name() + SHM_SEM_ELEMS + SHM_COMM_CHAN_NAME;
        requests_available        = sem_open(channel.c_str(), 0);
        ASSERT_NE(requests_available, SEM_FAILED);

        directory =
            std::filesystem::temp_directory_path() /
            ("capio_copy_file_range_utils_" + std::to_string(getpid()) + "_" + std::to_string(tid));
        std::filesystem::create_directories(directory);
    }

    void TearDown() override {
        for (const int fd : kernel_fds) {
            close(fd);
        }
        for (const int fd : {CAPIO_FD_IN, CAPIO_FD_OUT}) {
            if (fd_table->contains(fd)) {
                fd_table->remove(fd);
            }
        }
        sem_close(requests_available);
        // The destructors remove the shared memory of the client.
        delete thread_context;
        thread_context  = nullptr;
        cache           = nullptr;
        client_requests = nullptr;
        std::filesystem::remove_all(directory);
    }

    // A file of the kernel holding `content`, open with `flags`, at offset 0.
    int kernel_file(const std::string &name, const std::string &content, const int flags = O_RDWR) {
        const auto path = directory / name;
        const int fd    = open(path.c_str(), O_CREAT | O_TRUNC | O_RDWR, 0644);
        EXPECT_GE(fd, 0);
        EXPECT_EQ(write(fd, content.data(), content.size()), static_cast<ssize_t>(content.size()));
        close(fd);
        const int reopened = open(path.c_str(), flags);
        EXPECT_GE(reopened, 0);
        kernel_fds.push_back(reopened);
        return reopened;
    }

    std::string file_content(const std::string &name) const {
        std::string content;
        const int fd = open((directory / name).c_str(), O_RDONLY);
        char buffer[4096];
        ssize_t n;
        while ((n = read(fd, buffer, sizeof(buffer))) > 0) {
            content.append(buffer, n);
        }
        close(fd);
        return content;
    }

    // A descriptor CAPIO handles, at file offset `offset`.
    void capio_fd(const int fd, const char *path, const off64_t offset, const int flags = O_RDWR) {
        fd_table->add(fd, path, offset, 0, flags, false);
    }

    // The replies the server sends to the next requests, in order.
    static void server_replies(const std::vector<off64_t> &values) {
        for (const off64_t value : values) {
            TestClientRequests::responses().write(&value);
        }
    }

    // The reply of the server to the next stat
    static void server_replies_stat(const off64_t size, const mode_t mode) {
        struct stat statbuf{};
        statbuf.st_size = size;
        statbuf.st_mode = mode;
        TestClientRequests::responses().write(reinterpret_cast<const off_t *>(&statbuf),
                                              sizeof(statbuf));
    }

    int pending_requests() const {
        int value = 0;
        sem_getvalue(requests_available, &value);
        return value;
    }

    // The next request the client sent to the server.
    static std::string next_request() {
        char request[CAPIO_REQ_MAX_SIZE];
        TestClientRequests::requests().read(request);
        return request;
    }

    static std::string expected_request(const char *format, ...) {
        char request[CAPIO_REQ_MAX_SIZE];
        va_list args;
        va_start(args, format);
        vsnprintf(request, sizeof(request), format, args);
        va_end(args);
        return request;
    }
};

TEST_F(CopyFileRangeHandlerTest, maxRwCountIsIntMaxRoundedDownToAPage) {
    const auto page = static_cast<off64_t>(sysconf(_SC_PAGESIZE));
    EXPECT_EQ(maxRwCount() % page, 0);
    EXPECT_LE(maxRwCount(), INT_MAX);
    EXPECT_GT(maxRwCount(), INT_MAX - page);
}

TEST_F(CopyFileRangeHandlerTest, accessModesOfAnEnd) {
    CPCopyFileRangeEnd_t end;
    end.flags = O_RDONLY;
    EXPECT_TRUE(end.isReadable());
    EXPECT_FALSE(end.isWritable());
    end.flags = O_WRONLY | O_APPEND;
    EXPECT_FALSE(end.isReadable());
    EXPECT_TRUE(end.isWritable());
    end.flags = O_RDWR;
    EXPECT_TRUE(end.isReadable());
    EXPECT_TRUE(end.isWritable());
    // the access mode of descriptors used only with ioctl
    end.flags = O_ACCMODE;
    EXPECT_FALSE(end.isReadable());
    EXPECT_FALSE(end.isWritable());
    end.flags = O_PATH | O_RDWR;
    EXPECT_FALSE(end.isReadable());
    EXPECT_FALSE(end.isWritable());
}

TEST_F(CopyFileRangeHandlerTest, endOfAKernelFileStartsAtItsFileOffset) {
    const int fd = kernel_file("in", "abcdefgh");
    ASSERT_EQ(lseek(fd, 3, SEEK_SET), 3);

    const auto end = gatherEnd(fd, nullptr);
    EXPECT_TRUE(end.is_open);
    EXPECT_FALSE(end.is_capio);
    EXPECT_TRUE(end.is_regular);
    EXPECT_FALSE(end.is_dir);
    EXPECT_EQ(end.flags & O_ACCMODE, O_RDWR);
    EXPECT_EQ(end.size, 8);
    EXPECT_EQ(end.position, 3);
    // nothing is asked to the server for a descriptor of the kernel
    EXPECT_EQ(pending_requests(), 0);
}

TEST_F(CopyFileRangeHandlerTest, endOfAKernelFileWithAnOffsetStartsAtTheOffset) {
    const int fd  = kernel_file("in", "abcdefgh");
    loff_t offset = 5;

    const auto end = gatherEnd(fd, &offset);
    EXPECT_EQ(end.position, 5);
    EXPECT_EQ(end.offset, &offset);
    EXPECT_EQ(lseek(fd, 0, SEEK_CUR), 0);
}

TEST_F(CopyFileRangeHandlerTest, endOfAKernelDirectoryAndOfAPipe) {
    const int dir = open(directory.c_str(), O_RDONLY | O_DIRECTORY);
    ASSERT_GE(dir, 0);
    kernel_fds.push_back(dir);
    const auto dir_end = gatherEnd(dir, nullptr);
    EXPECT_TRUE(dir_end.is_open);
    EXPECT_TRUE(dir_end.is_dir);
    EXPECT_FALSE(dir_end.is_regular);

    int pipe_fds[2];
    ASSERT_EQ(pipe(pipe_fds), 0);
    kernel_fds.insert(kernel_fds.end(), {pipe_fds[0], pipe_fds[1]});
    const auto pipe_end = gatherEnd(pipe_fds[0], nullptr);
    EXPECT_TRUE(pipe_end.is_open);
    EXPECT_FALSE(pipe_end.is_dir);
    EXPECT_FALSE(pipe_end.is_regular);
}

TEST_F(CopyFileRangeHandlerTest, endOfADescriptorThatIsNotOpen) {
    const int fd = kernel_file("in", "abcd");
    ASSERT_EQ(close(fd), 0);
    kernel_fds.clear();

    EXPECT_FALSE(gatherEnd(fd, nullptr).is_open);
    EXPECT_FALSE(gatherEnd(-1, nullptr).is_open);
}

TEST_F(CopyFileRangeHandlerTest, endOfACapioFileAsksTheServerForItsSize) {
    capio_fd(CAPIO_FD_IN, "/capio/in", 3, O_RDONLY);
    server_replies_stat(10, S_IFREG | 0644);

    const auto end = gatherEnd(CAPIO_FD_IN, nullptr);
    EXPECT_TRUE(end.is_open);
    EXPECT_TRUE(end.is_capio);
    EXPECT_TRUE(end.is_regular);
    EXPECT_FALSE(end.is_dir);
    EXPECT_EQ(end.flags & O_ACCMODE, O_RDONLY);
    EXPECT_EQ(end.size, 10);
    EXPECT_EQ(end.saved_fd_offset, 3);
    EXPECT_EQ(end.position, 3);

    ASSERT_EQ(pending_requests(), 1);
    EXPECT_EQ(next_request(), expected_request("%04d %ld %d", CAPIO_REQUEST_FSTAT, tid,
                                               static_cast<int>(CAPIO_FD_IN)));
}

TEST_F(CopyFileRangeHandlerTest, endOfACapioFileWithAnOffsetKeepsTheFileOffset) {
    capio_fd(CAPIO_FD_IN, "/capio/in", 3);
    server_replies_stat(10, S_IFREG | 0644);
    loff_t offset = 7;

    const auto end = gatherEnd(CAPIO_FD_IN, &offset);
    EXPECT_EQ(end.position, 7);
    EXPECT_EQ(end.saved_fd_offset, 3);
}

TEST_F(CopyFileRangeHandlerTest, endOfACapioDirectory) {
    capio_fd(CAPIO_FD_IN, "/capio/dir", 0, O_RDONLY | O_DIRECTORY);
    server_replies_stat(4096, S_IFDIR | 0755);

    const auto end = gatherEnd(CAPIO_FD_IN, nullptr);
    EXPECT_TRUE(end.is_dir);
    EXPECT_FALSE(end.is_regular);
}

TEST_F(CopyFileRangeHandlerTest, kernelReadWithAnOffsetLeavesTheFileOffset) {
    const int fd   = kernel_file("in", "abcdefgh");
    loff_t offset  = 2;
    auto end       = gatherEnd(fd, &offset);
    char buffer[4] = {};

    EXPECT_EQ(readEnd(end, buffer, 4), 4);
    EXPECT_EQ(std::string(buffer, 4), "cdef");
    EXPECT_EQ(end.position, 6);
    EXPECT_EQ(lseek(fd, 0, SEEK_CUR), 0);
}

TEST_F(CopyFileRangeHandlerTest, kernelReadWithoutAnOffsetMovesTheFileOffset) {
    const int fd   = kernel_file("in", "abcdefgh");
    auto end       = gatherEnd(fd, nullptr);
    char buffer[4] = {};

    EXPECT_EQ(readEnd(end, buffer, 4), 4);
    EXPECT_EQ(std::string(buffer, 4), "abcd");
    EXPECT_EQ(lseek(fd, 0, SEEK_CUR), 4);
    // and at the end of the file, a read returns 0
    EXPECT_EQ(readEnd(end, buffer, 4), 4);
    EXPECT_EQ(readEnd(end, buffer, 4), 0);
}

TEST_F(CopyFileRangeHandlerTest, kernelReadOfAWriteOnlyFileFails) {
    const int fd   = kernel_file("in", "abcd", O_WRONLY);
    auto end       = gatherEnd(fd, nullptr);
    char buffer[4] = {};

    EXPECT_EQ(readEnd(end, buffer, 4), -EBADF);
}

TEST_F(CopyFileRangeHandlerTest, kernelWriteWithAndWithoutAnOffset) {
    const int fd  = kernel_file("out", "12345678");
    loff_t offset = 4;
    auto with     = gatherEnd(fd, &offset);
    EXPECT_EQ(writeEnd(with, "xy", 2), 2);
    EXPECT_EQ(with.position, 6);
    EXPECT_EQ(lseek(fd, 0, SEEK_CUR), 0);

    auto without = gatherEnd(fd, nullptr);
    EXPECT_EQ(writeEnd(without, "ab", 2), 2);
    EXPECT_EQ(lseek(fd, 0, SEEK_CUR), 2);
    EXPECT_EQ(file_content("out"), "ab34xy78");
}

TEST_F(CopyFileRangeHandlerTest, writeAllReportsAWriteThatFails) {
    const int fd  = kernel_file("out", "", O_RDONLY);
    auto end      = gatherEnd(fd, nullptr);
    off64_t error = 0;

    EXPECT_EQ(writeAll(end, "abcd", 4, error), 0);
    EXPECT_EQ(error, -EBADF);
}

TEST_F(CopyFileRangeHandlerTest, unreadGivesBackTheBytesNotCopied) {
    const int fd  = kernel_file("in", "abcdefgh");
    loff_t offset = 1;
    auto with     = gatherEnd(fd, &offset);
    with.position = 7;
    unread(with, 3);
    EXPECT_EQ(with.position, 4);

    ASSERT_EQ(lseek(fd, 6, SEEK_SET), 6);
    auto without = gatherEnd(fd, nullptr);
    unread(without, 2);
    EXPECT_EQ(lseek(fd, 0, SEEK_CUR), 4);
}

TEST_F(CopyFileRangeHandlerTest, finishOfAKernelEndAdvancesTheOffsetOfTheCaller) {
    const int fd  = kernel_file("in", "abcdefgh");
    loff_t offset = 2;
    auto with     = gatherEnd(fd, &offset);
    finishEnd(with, 5);
    EXPECT_EQ(offset, 7);
    EXPECT_EQ(lseek(fd, 0, SEEK_CUR), 0);

    // without an offset, the reads and writes already moved the file offset
    ASSERT_EQ(lseek(fd, 3, SEEK_SET), 3);
    auto without = gatherEnd(fd, nullptr);
    finishEnd(without, 5);
    EXPECT_EQ(lseek(fd, 0, SEEK_CUR), 3);
    EXPECT_EQ(pending_requests(), 0);
}

TEST_F(CopyFileRangeHandlerTest, throughBufferCopiesMoreThanOneChunk) {
    // more than three cache lines, and not a multiple of one
    std::string content(3 * get_cache_line_size() + 17, '\0');
    for (size_t i = 0; i < content.size(); ++i) {
        content[i] = static_cast<char>('a' + i % 26);
    }
    const int in  = kernel_file("in", content, O_RDONLY);
    const int out = kernel_file("out", "", O_WRONLY);
    auto in_end   = gatherEnd(in, nullptr);
    auto out_end  = gatherEnd(out, nullptr);
    off64_t error = 0;

    EXPECT_EQ(throughBuffer(in_end, out_end, content.size(), error),
              static_cast<off64_t>(content.size()));
    EXPECT_EQ(error, 0);
    EXPECT_EQ(lseek(in, 0, SEEK_CUR), static_cast<off_t>(content.size()));
    EXPECT_EQ(lseek(out, 0, SEEK_CUR), static_cast<off_t>(content.size()));
    EXPECT_EQ(file_content("out"), content);
}

TEST_F(CopyFileRangeHandlerTest, throughBufferWithOffsetsLeavesTheFileOffsets) {
    const int in   = kernel_file("in", "abcdefgh", O_RDONLY);
    const int out  = kernel_file("out", "12345678", O_WRONLY);
    loff_t off_in  = 2;
    loff_t off_out = 1;
    auto in_end    = gatherEnd(in, &off_in);
    auto out_end   = gatherEnd(out, &off_out);
    off64_t error  = 0;

    EXPECT_EQ(throughBuffer(in_end, out_end, 4, error), 4);
    EXPECT_EQ(in_end.position, 6);
    EXPECT_EQ(out_end.position, 5);
    EXPECT_EQ(lseek(in, 0, SEEK_CUR), 0);
    EXPECT_EQ(lseek(out, 0, SEEK_CUR), 0);
    EXPECT_EQ(file_content("out"), "1cdef678");
}

TEST_F(CopyFileRangeHandlerTest, throughBufferStopsAtTheEndOfTheInput) {
    const int in  = kernel_file("in", "abcd", O_RDONLY);
    const int out = kernel_file("out", "", O_WRONLY);
    auto in_end   = gatherEnd(in, nullptr);
    auto out_end  = gatherEnd(out, nullptr);
    off64_t error = 0;

    EXPECT_EQ(throughBuffer(in_end, out_end, 100, error), 4);
    EXPECT_EQ(error, 0);
    EXPECT_EQ(throughBuffer(in_end, out_end, 100, error), 0);
    EXPECT_EQ(error, 0);
}

TEST_F(CopyFileRangeHandlerTest, throughBufferReportsAReadThatFails) {
    const int in  = kernel_file("in", "abcd", O_WRONLY);
    const int out = kernel_file("out", "", O_WRONLY);
    auto in_end   = gatherEnd(in, nullptr);
    auto out_end  = gatherEnd(out, nullptr);
    off64_t error = 0;

    EXPECT_EQ(throughBuffer(in_end, out_end, 4, error), 0);
    EXPECT_EQ(error, -EBADF);
}

TEST_F(CopyFileRangeHandlerTest, throughBufferGivesBackTheInputAfterAWriteThatFails) {
    // The output cannot grow past 4096 bytes: of the 8192 bytes read, only 4096 are written, the
    // next write fails with EFBIG, and the input goes back to the first byte not copied.
    const std::string content(8192, 'x');
    const int in         = kernel_file("in", content, O_RDONLY);
    const int out        = kernel_file("out", "", O_WRONLY);
    loff_t off_in        = 0;
    auto implicit        = gatherEnd(in, nullptr);
    auto explicit_offset = gatherEnd(in, &off_in);
    auto out_end         = gatherEnd(out, nullptr);

    rlimit previous{};
    ASSERT_EQ(getrlimit(RLIMIT_FSIZE, &previous), 0);
    const rlimit limited{4096, previous.rlim_max};
    // without this, a write past the limit kills the process with SIGXFSZ
    const auto previous_handler = signal(SIGXFSZ, SIG_IGN);
    ASSERT_EQ(setrlimit(RLIMIT_FSIZE, &limited), 0);

    off64_t error        = 0;
    const off64_t copied = throughBuffer(implicit, out_end, 8192, error);
    // the same, with the input read at an offset passed by the caller
    ASSERT_EQ(ftruncate(out, 0), 0);
    ASSERT_EQ(lseek(out, 0, SEEK_SET), 0);
    off64_t explicit_error        = 0;
    const off64_t explicit_copied = throughBuffer(explicit_offset, out_end, 8192, explicit_error);

    ASSERT_EQ(setrlimit(RLIMIT_FSIZE, &previous), 0);
    signal(SIGXFSZ, previous_handler);

    EXPECT_EQ(copied, 4096);
    EXPECT_EQ(error, -EFBIG);
    EXPECT_EQ(lseek(in, 0, SEEK_CUR), 4096);
    EXPECT_EQ(explicit_copied, 4096);
    EXPECT_EQ(explicit_error, -EFBIG);
    EXPECT_EQ(explicit_offset.position, 4096);
}

TEST_F(CopyFileRangeHandlerTest, seekOfACapioEndOnlyWhenTheFileOffsetDiffers) {
    capio_fd(CAPIO_FD_IN, "/capio/in", 3);
    CPCopyFileRangeEnd_t end;
    end.fd       = CAPIO_FD_IN;
    end.is_capio = true;

    end.position = 3;
    seekEnd(end);
    EXPECT_EQ(pending_requests(), 0);

    end.position = 9;
    server_replies({9});
    seekEnd(end);
    EXPECT_EQ(fd_table->offset(CAPIO_FD_IN), 9);
    ASSERT_EQ(pending_requests(), 1);
    EXPECT_EQ(next_request(), expected_request("%04d %ld %d %zu", CAPIO_REQUEST_SEEK, tid,
                                               static_cast<int>(CAPIO_FD_IN), 9UL));
}

TEST_F(CopyFileRangeHandlerTest, onServerAsksUntilTheEndOfTheInput) {
    CPCopyFileRangeEnd_t in, out;
    in.fd        = CAPIO_FD_IN;
    in.position  = 2;
    out.fd       = CAPIO_FD_OUT;
    out.position = 5;
    // the server copies 4 bytes, then 3, then reaches the end of the input
    server_replies({4, 3, 0});

    off64_t error = 0;
    EXPECT_EQ(onServer(in, out, 100, error), 7);
    EXPECT_EQ(error, 0);
    EXPECT_EQ(in.position, 9);
    EXPECT_EQ(out.position, 12);

    // each request starts where the previous one stopped
    ASSERT_EQ(pending_requests(), 3);
    const char *format = "%04d %ld %d %d %ld %ld %ld";
    const int fd_in = CAPIO_FD_IN, fd_out = CAPIO_FD_OUT;
    EXPECT_EQ(next_request(), expected_request(format, CAPIO_REQUEST_COPY_FILE_RANGE, tid, fd_in,
                                               fd_out, 2L, 5L, 100L));
    EXPECT_EQ(next_request(), expected_request(format, CAPIO_REQUEST_COPY_FILE_RANGE, tid, fd_in,
                                               fd_out, 6L, 9L, 96L));
    EXPECT_EQ(next_request(), expected_request(format, CAPIO_REQUEST_COPY_FILE_RANGE, tid, fd_in,
                                               fd_out, 9L, 12L, 93L));
}

TEST_F(CopyFileRangeHandlerTest, onServerStopsAtTheCount) {
    CPCopyFileRangeEnd_t in, out;
    in.fd  = CAPIO_FD_IN;
    out.fd = CAPIO_FD_OUT;
    server_replies({4, 4});

    off64_t error = 0;
    EXPECT_EQ(onServer(in, out, 8, error), 8);
    EXPECT_EQ(pending_requests(), 2);
}

TEST_F(CopyFileRangeHandlerTest, onServerStopsWhenTheServerOfTheInputIsLost) {
    CPCopyFileRangeEnd_t in, out;
    in.fd  = CAPIO_FD_IN;
    out.fd = CAPIO_FD_OUT;
    server_replies({4, CAPIO_REPLY_SERVER_LOST});

    off64_t error = 0;
    EXPECT_EQ(onServer(in, out, 8, error), 4); // the bytes copied before
    EXPECT_EQ(error, -EIO);
    EXPECT_EQ(in.position, 4);
}

TEST_F(CopyFileRangeHandlerTest, finishOfACapioEnd) {
    capio_fd(CAPIO_FD_IN, "/capio/in", 3);
    capio_fd(CAPIO_FD_OUT, "/capio/out", 0);

    // with an offset passed by the caller: the offset advances, the file offset stays at 3
    loff_t offset = 10;
    CPCopyFileRangeEnd_t with;
    with.fd              = CAPIO_FD_IN;
    with.is_capio        = true;
    with.offset          = &offset;
    with.saved_fd_offset = 3;
    with.position        = 14;
    finishEnd(with, 4);
    EXPECT_EQ(offset, 14);
    EXPECT_EQ(fd_table->offset(CAPIO_FD_IN), 3);
    EXPECT_EQ(pending_requests(), 0);

    // without: the file offset moves past the bytes copied, on the client and on the server
    CPCopyFileRangeEnd_t without;
    without.fd       = CAPIO_FD_OUT;
    without.is_capio = true;
    without.position = 6;
    server_replies({6});
    finishEnd(without, 6);
    EXPECT_EQ(fd_table->offset(CAPIO_FD_OUT), 6);
    ASSERT_EQ(pending_requests(), 1);
    EXPECT_EQ(next_request(), expected_request("%04d %ld %d %zu", CAPIO_REQUEST_SEEK, tid,
                                               static_cast<int>(CAPIO_FD_OUT), 6UL));
}

TEST_F(CopyFileRangeHandlerTest, kernelWriteWithAnOffsetThatFailsKeepsThePosition) {
    const int fd  = kernel_file("out", "abcd", O_RDONLY);
    loff_t offset = 2;
    auto end      = gatherEnd(fd, &offset);

    EXPECT_EQ(writeEnd(end, "xy", 2), -EBADF);
    EXPECT_EQ(end.position, 2);
}

TEST_F(CopyFileRangeHandlerTest, unreadOfACapioEndMovesItsPosition) {
    CPCopyFileRangeEnd_t end;
    end.is_capio = true;
    end.position = 7;

    unread(end, 3);
    EXPECT_EQ(end.position, 4);
}

TEST_F(CopyFileRangeHandlerTest, throughBufferReportsABufferThatCannotBeMapped) {
    CPCopyFileRangeEnd_t in, out;
    off64_t error = 0;

    // mmap refuses an empty mapping
    EXPECT_EQ(throughBuffer(in, out, 0, error), 0);
    EXPECT_EQ(error, -ENOMEM);
}

TEST_F(CopyFileRangeHandlerTest, copyFileRangeBetweenKernelDescriptorsIsTheKernels) {
    const int in  = kernel_file("in", "abcd");
    const int out = kernel_file("out", "");

    EXPECT_EQ(copyFileRange(in, nullptr, out, nullptr, 4, 0), CAPIO_TO_KERNEL);
}

TEST_F(CopyFileRangeHandlerTest, copyFileRangeRefusesFlagsAndDescriptorsThatAreNotOpen) {
    capio_fd(CAPIO_FD_IN, "/capio/in", 0);

    EXPECT_EQ(copyFileRange(CAPIO_FD_IN, nullptr, -1, nullptr, 4, 1), -EINVAL);
    EXPECT_EQ(copyFileRange(-1, nullptr, CAPIO_FD_IN, nullptr, 4, 0), -EBADF);
    EXPECT_EQ(pending_requests(), 0);

    server_replies_stat(10, S_IFREG | 0644);
    EXPECT_EQ(copyFileRange(CAPIO_FD_IN, nullptr, -1, nullptr, 4, 0), -EBADF);
}

TEST_F(CopyFileRangeHandlerTest, copyFileRangeOfADirectoryOrAPipeFails) {
    capio_fd(CAPIO_FD_IN, "/capio/in", 0);
    const int out = kernel_file("out", "");

    server_replies_stat(4096, S_IFDIR | 0755);
    EXPECT_EQ(copyFileRange(CAPIO_FD_IN, nullptr, out, nullptr, 4, 0), -EISDIR);

    int pipe_fds[2];
    ASSERT_EQ(pipe(pipe_fds), 0);
    kernel_fds.insert(kernel_fds.end(), {pipe_fds[0], pipe_fds[1]});
    server_replies_stat(10, S_IFREG | 0644);
    EXPECT_EQ(copyFileRange(CAPIO_FD_IN, nullptr, pipe_fds[1], nullptr, 4, 0), -EINVAL);
}

TEST_F(CopyFileRangeHandlerTest, copyFileRangeFromANegativeOffsetFails) {
    capio_fd(CAPIO_FD_IN, "/capio/in", 0);
    const int out = kernel_file("out", "");
    loff_t offset = -1;

    server_replies_stat(10, S_IFREG | 0644);
    EXPECT_EQ(copyFileRange(CAPIO_FD_IN, &offset, out, nullptr, 0, 0), -EINVAL);
}

TEST_F(CopyFileRangeHandlerTest, copyFileRangeReportsAnErrorWhenNothingIsCopied) {
    // a regular file, readable, whose first byte cannot be read
    const int in = open("/proc/self/mem", O_RDONLY);
    ASSERT_GE(in, 0);
    kernel_fds.push_back(in);
    capio_fd(CAPIO_FD_OUT, "/capio/out", 0);

    server_replies_stat(0, S_IFREG | 0644);
    EXPECT_EQ(copyFileRange(in, nullptr, CAPIO_FD_OUT, nullptr, 4, 0), -EIO);
}

#endif // CAPIO_TEST_UNIT_POSIX_COPY_FILE_RANGE_HPP
