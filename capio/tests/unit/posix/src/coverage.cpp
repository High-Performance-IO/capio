#include <gtest/gtest.h>

#include "calf/SyscallLogger.h"
#include "common/constants.hpp"
#include "common/env.hpp"

#include <chrono>
#include <dirent.h>
#include <fcntl.h>
#include <functional>
#include <limits>
#include <sys/uio.h>
#include <thread>
#include <unistd.h>

#include "handlers/capio_descriptor.hpp"
#include "handlers/capio_directory.hpp"
#include "handlers/capio_metadata.hpp"
#include "handlers/capio_open.hpp"
#include "handlers/capio_read.hpp"
#include "handlers/capio_seek.hpp"
#include "handlers/capio_stat.hpp"
#include "handlers/capio_write.hpp"
#include "syscall/capio_syscall_adapter.hpp"
#include "test_client_requests.hpp"
#include "utils/path_resolver.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

class CapioCoverageTest : public testing::Test {
  protected:
    ProcessState *state                      = nullptr;
    ThreadContext *context                   = nullptr;
    ProcessState *previous_process_state     = nullptr;
    FileDescriptorTable *previous_fd_table   = nullptr;
    ThreadContext *previous_thread_context   = nullptr;
    Cache *previous_cache                    = nullptr;
    ClientRequests *previous_client_requests = nullptr;

    void SetUp() override {
        previous_process_state   = process_state;
        previous_fd_table        = fd_table;
        previous_thread_context  = thread_context;
        previous_cache           = cache;
        previous_client_requests = client_requests;

        state         = new ProcessState();
        process_state = state;
        fd_table      = &state->getFdTable();

        static long next_tid = 7000;
        context              = new ThreadContext(next_tid++);
        thread_context       = context;
        cache                = &context->getCache();
        client_requests      = &context->getRequests();
    }

    void TearDown() override {
        delete context;
        delete state;

        process_state   = previous_process_state;
        fd_table        = previous_fd_table;
        thread_context  = previous_thread_context;
        cache           = previous_cache;
        client_requests = previous_client_requests;
    }

    static void writeStatReply(const struct stat &st) {
        TestClientRequests::responses().write(reinterpret_cast<const off_t *>(&st), sizeof(st));
    }

    static void writeReply(const off_t value) { TestClientRequests::responses().write(&value); }

    CPResult_t withReplies(const int count, std::function<void(int)> reply,
                           std::function<CPResult_t()> call) {
        std::thread responder([this, count, reply] {
            DISABLE_LOGGER();
            thread_context  = context;
            cache           = &context->getCache();
            client_requests = &context->getRequests();
            char request[CAPIO_REQ_MAX_SIZE];
            for (int i = 0; i < count; ++i) {
                TestClientRequests::requests().read(request);
                reply(i);
            }
        });
        auto result = call();
        responder.join();
        return result;
    }
};

TEST_F(CapioCoverageTest, SeekHandlesOffsetsAndSparseRequests) {
    DISABLE_LOGGER();
    const auto path = PathResolver::capioDir() / "seek";
    fd_table->add(3, path.native(), 10, 100, O_RDWR, false);

    off_t response = 0;
    auto result    = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioSeek::lseek(3, 20, SEEK_SET); });
    EXPECT_EQ(result.value_or(-999), 20);
    EXPECT_EQ(CapioSeek::lseek(3, -1, SEEK_SET).value_or(-999), -EINVAL);
    result = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioSeek::lseek(3, 5, SEEK_CUR); });
    EXPECT_EQ(result.value_or(-999), 25);
    fd_table->setOffset(3, 0);
    EXPECT_EQ(CapioSeek::lseek(3, -1, SEEK_CUR).value_or(-999), -EINVAL);
    fd_table->setOffset(3, std::numeric_limits<off64_t>::max());
    EXPECT_EQ(CapioSeek::lseek(3, 1, SEEK_CUR).value_or(-999), -EINVAL);
    EXPECT_EQ(CapioSeek::lseek(3, 0, 42).value_or(-999), -EINVAL);
    EXPECT_FALSE(CapioSeek::lseek(99, 0, SEEK_SET).has_value());

    struct stat file{};
    file.st_size = 100;
    result       = withReplies(
        2,
        [&file, &response](int i) {
            if (i == 0) {
                writeStatReply(file);
            } else {
                writeReply(response);
            }
        },
        [&] { return CapioSeek::lseek(3, -5, SEEK_END); });
    EXPECT_EQ(result.value_or(-999), 95);

    file.st_size = CAPIO_REPLY_SERVER_LOST;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioSeek::lseek(3, 0, SEEK_END); });
    EXPECT_EQ(result.value_or(-999), -EIO);

    file.st_size = 100;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioSeek::lseek(3, -200, SEEK_END); });
    EXPECT_EQ(result.value_or(-999), -EINVAL);

    response = 30;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioSeek::lseek(3, 0, SEEK_DATA); });
    EXPECT_EQ(result.value_or(-999), 30);
    response = -1;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioSeek::lseek(3, 30, SEEK_DATA); });
    EXPECT_EQ(result.value_or(-999), -ENXIO);

    response = 40;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioSeek::lseek(3, 0, SEEK_HOLE); });
    EXPECT_EQ(result.value_or(-999), 40);
    response = -1;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioSeek::lseek(3, 40, SEEK_HOLE); });
    EXPECT_EQ(result.value_or(-999), -ENXIO);
}

TEST_F(CapioCoverageTest, StatHandlesMetadataAndServerFailures) {
    DISABLE_LOGGER();
    const auto path = PathResolver::capioDir() / "stat_metadata";
    fd_table->add(3, path.native(), 0, 5000, O_RDWR, false);
    process_state->setCurrentDir(PathResolver::capioDir());

    struct stat file{};
    file.st_mode = S_IFREG | 0600;
    file.st_size = 5000;
    struct stat out{};
    auto result = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::stat(path.c_str(), &out); });
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, 0);
    EXPECT_EQ(out.st_size, 5000);
    EXPECT_EQ(out.st_dev, 100);

    file.st_mode = S_IFDIR | 0700;
    file.st_size = 123;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::lstat(path.c_str(), &out); });
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, 0);
    EXPECT_EQ(out.st_size, 4096);

    file.st_size = -1;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::stat(path.c_str(), &out); });
    EXPECT_EQ(result.value_or(-999), -ENOENT);
    file.st_size = CAPIO_REPLY_SERVER_LOST;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::stat(path.c_str(), &out); });
    EXPECT_EQ(result.value_or(-999), -EIO);
    file.st_size = CAPIO_REPLY_EXCLUDED;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::stat(path.c_str(), &out); });
    EXPECT_FALSE(result.has_value());

    file.st_size = 5000;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::stat(path.c_str(), nullptr); });
    EXPECT_EQ(result.value_or(-999), -EFAULT);
    EXPECT_FALSE(CapioStat::stat(nullptr, &out).has_value());
    EXPECT_FALSE(CapioStat::lstat(nullptr, &out).has_value());
    EXPECT_FALSE(CapioStat::stat("/tmp/capio_stat_outside", &out).has_value());

    file.st_mode = S_IFREG | 0600;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); }, [&] { return CapioStat::fstat(3, &out); });
    EXPECT_EQ(result.value_or(-999), 0);
    file.st_size = -1;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); }, [&] { return CapioStat::fstat(3, &out); });
    EXPECT_EQ(result.value_or(-999), -ENOENT);
    file.st_size = CAPIO_REPLY_SERVER_LOST;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); }, [&] { return CapioStat::fstat(3, &out); });
    EXPECT_EQ(result.value_or(-999), -EIO);
    file.st_size = 5000;
    result       = withReplies(
        1, [&file](int) { writeStatReply(file); }, [&] { return CapioStat::fstat(3, nullptr); });
    EXPECT_EQ(result.value_or(-999), -EFAULT);
    EXPECT_FALSE(CapioStat::fstat(99, &out).has_value());

    EXPECT_FALSE(CapioStat::fstatat(AT_FDCWD, nullptr, &out, 0).has_value());
    result = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::fstatat(3, nullptr, &out, AT_EMPTY_PATH); });
    EXPECT_EQ(result.value_or(-999), 0);

    struct statx statx{};
    result = withReplies(
        1, [&file](int) { writeStatReply(file); },
        [&] { return CapioStat::statx(AT_FDCWD, path.c_str(), 0, STATX_BASIC_STATS, &statx); });
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, 0);
    EXPECT_EQ(statx.stx_size, 5000);
    EXPECT_FALSE(CapioStat::statx(AT_FDCWD, nullptr, 0, 0, &statx).has_value());
    EXPECT_FALSE(CapioStat::statx(AT_FDCWD, path.c_str(), 0, 0, nullptr).has_value());

    struct statfs fs{};
    result = CapioStat::fstatfs(3, &fs);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, 0);
    EXPECT_FALSE(CapioStat::fstatfs(99, &fs).has_value());
}

TEST_F(CapioCoverageTest, AccessHandlesServerRepliesAndPathFallbacks) {
    DISABLE_LOGGER();
    const auto path = PathResolver::capioDir() / "access_stat";
    process_state->setCurrentDir(PathResolver::capioDir());
    off_t response = 0;
    auto result    = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioStat::access(path.c_str(), F_OK); });
    EXPECT_EQ(result.value_or(-999), 0);
    response = -1;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioStat::access(path.c_str(), F_OK); });
    EXPECT_EQ(result.value_or(-999), -ENOENT);
    response = CAPIO_REPLY_EXCLUDED;
    result   = withReplies(
        1, [&response](int) { writeReply(response); },
        [&] { return CapioStat::access(path.c_str(), F_OK); });
    EXPECT_FALSE(result.has_value());
    EXPECT_FALSE(CapioStat::faccessat(AT_FDCWD, "/tmp/capio_access_outside", F_OK, 0).has_value());
    EXPECT_FALSE(CapioStat::faccessat(999999, "relative", F_OK, 0).has_value());
}

TEST_F(CapioCoverageTest, SyscallAdapterHandlesKernelFallbacks) {
    DISABLE_LOGGER();
    const char *outside = "/tmp/capio_adapter_outside";
    struct stat st{};
    struct statx statx{};
    struct statfs fs{};

    EXPECT_FALSE(
        CapioSyscallAdapter::faccessat(AT_FDCWD, reinterpret_cast<long>(outside), F_OK, 0, 0, 0)
            .has_value());
    EXPECT_EQ(CapioSyscallAdapter::chown(0, 0, 0, 0, 0, 0).value_or(-999), -EFAULT);
    EXPECT_EQ(CapioSyscallAdapter::fchownat(AT_FDCWD, 0, 0, 0, 0, 0).value_or(-999), -EFAULT);
    EXPECT_FALSE(CapioSyscallAdapter::dup3(7, 7, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::fcntl(99, F_GETFD, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::clone3(0, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::syncFileRange(99, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::ioctl(99, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::getdents(99, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::getdents64(99, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::mkdirAt(999999, reinterpret_cast<long>("relative"), 0700, 0, 0, 0)
            .has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::unlinkAt(999999, reinterpret_cast<long>("relative"), 0, 0, 0, 0)
            .has_value());
    EXPECT_FALSE(CapioSyscallAdapter::renameAt(999999, reinterpret_cast<long>("old"), 999999,
                                               reinterpret_cast<long>("new"), 0, 0)
                     .has_value());
    EXPECT_FALSE(CapioSyscallAdapter::lseek(99, 0, SEEK_SET, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::open(reinterpret_cast<long>(outside), O_RDONLY, 0, 0, 0, 0)
                     .has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::openAt(999999, reinterpret_cast<long>("relative"), O_RDONLY, 0, 0, 0)
            .has_value());
    EXPECT_FALSE(CapioSyscallAdapter::readv(99, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::writev(99, 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::stat(0, reinterpret_cast<long>(&st), 0, 0, 0, 0).has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::lstat(0, reinterpret_cast<long>(&st), 0, 0, 0, 0).has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::fstat(99, reinterpret_cast<long>(&st), 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::fstatat(AT_FDCWD, 0, reinterpret_cast<long>(&st), 0, 0, 0)
                     .has_value());
    EXPECT_FALSE(CapioSyscallAdapter::statx(AT_FDCWD, 0, 0, 0, reinterpret_cast<long>(&statx), 0)
                     .has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::fstatfs(99, reinterpret_cast<long>(&fs), 0, 0, 0, 0).has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::getxattr(reinterpret_cast<long>(outside), 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(
        CapioSyscallAdapter::lgetxattr(reinterpret_cast<long>(outside), 0, 0, 0, 0, 0).has_value());
    EXPECT_FALSE(CapioSyscallAdapter::fgetxattr(99, reinterpret_cast<long>("user.test"), 0, 0, 0, 0)
                     .has_value());
    EXPECT_FALSE(CapioSyscallAdapter::flistxattr(99, 0, 0, 0, 0, 0).has_value());
}
