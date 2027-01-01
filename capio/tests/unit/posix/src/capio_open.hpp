#ifndef CAPIO_TEST_UNIT_POSIX_CAPIO_OPEN_HPP
#define CAPIO_TEST_UNIT_POSIX_CAPIO_OPEN_HPP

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

#include "file_descriptor_table.hpp"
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

class CapioOpenTest : public testing::Test {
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

    static int descriptorCount() {
        DIR *dir = opendir("/proc/self/fd");
        if (dir == nullptr) {
            return -1;
        }
        int count = 0;
        while (readdir(dir) != nullptr) {
            ++count;
        }
        closedir(dir);
        return count;
    }

    static int pendingRequests() {
        const auto channel = get_capio_workflow_name() + SHM_SEM_ELEMS + SHM_COMM_CHAN_NAME;
        sem_t *sem         = sem_open(channel.c_str(), 0);
        if (sem == SEM_FAILED) {
            return -1;
        }
        int value = 0;
        sem_getvalue(sem, &value);
        sem_close(sem);
        return value;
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

TEST_F(CapioOpenTest, FailedExclusiveCreateClosesThePlaceholderDescriptor) {
    DISABLE_LOGGER();
    const auto path = PathResolver::capioDir() / "exclusive";
    ASSERT_TRUE(PathResolver::isCapioPath(path));
    const int before = descriptorCount();
    ASSERT_NE(before, -1);

    for (int i = 0; i < 3; ++i) {
        std::thread responder([this] {
            DISABLE_LOGGER();
            thread_context  = context;
            cache           = &context->getCache();
            client_requests = &context->getRequests();
            char request[CAPIO_REQ_MAX_SIZE];
            TestClientRequests::requests().read(request);
            off_t response = 1; // CAPIO_REPLY_FILE_EXISTS
            TestClientRequests::responses().write(&response);
        });
        const auto result = CapioOpen::open(path.native(), O_CREAT | O_EXCL | O_WRONLY, 0600);
        responder.join();
        EXPECT_EQ(result.value_or(-999), -EEXIST);
    }

    EXPECT_EQ(descriptorCount(), before);
}

TEST_F(CapioOpenTest, TruncatingOpenSendsTruncateRequest) {
    DISABLE_LOGGER();
    const auto path = PathResolver::capioDir() / "truncate";
    ASSERT_TRUE(PathResolver::isCapioPath(path));
    bool second_request = false;

    std::thread responder([this, &second_request] {
        DISABLE_LOGGER();
        thread_context  = context;
        cache           = &context->getCache();
        client_requests = &context->getRequests();
        char request[CAPIO_REQ_MAX_SIZE];
        TestClientRequests::requests().read(request);
        off_t response = 0;
        TestClientRequests::responses().write(&response);

        for (int i = 0; i < 20 && !second_request; ++i) {
            if (pendingRequests() > 0) {
                TestClientRequests::requests().read(request);
                second_request = true;
                TestClientRequests::responses().write(&response);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
    });

    const auto result = CapioOpen::open(path.native(), O_WRONLY | O_TRUNC, 0600);
    responder.join();
    ASSERT_TRUE(result.has_value());
    EXPECT_GE(*result, 0);
    EXPECT_TRUE(second_request);
}

TEST_F(CapioOpenTest, ReadWriteAccessModesAreEnforced) {
    DISABLE_LOGGER();
    const auto path = PathResolver::capioDir() / "access";
    ASSERT_TRUE(PathResolver::isCapioPath(path));

    fd_table->add(3, path.native(), 0, 0, O_RDONLY, false);
    EXPECT_EQ(CapioWrite::write(3, "x", 1).value_or(-999), -EBADF);

    char byte = 0;
    fd_table->add(4, path.native(), 0, 0, O_WRONLY, false);
    EXPECT_EQ(CapioRead::read(4, &byte, 0).value_or(-999), -EBADF);

    iovec iov{&byte, 0};
    fd_table->add(5, path.native(), 0, 0, O_RDONLY, false);
    EXPECT_EQ(CapioWrite::writev(5, &iov, 1).value_or(-999), -EBADF);

    fd_table->add(6, path.native(), 0, 0, O_WRONLY, false);
    EXPECT_EQ(CapioRead::readv(6, &iov, 1).value_or(-999), -EBADF);
}

TEST_F(CapioOpenTest, ReadWriteRejectUnsupportedAccessModes) {
    DISABLE_LOGGER();
    const auto path = PathResolver::capioDir() / "access";
    char byte       = 0;
    iovec iov{&byte, 0};

    fd_table->add(7, path.native(), 0, 0, O_ACCMODE, false);
    EXPECT_EQ(CapioRead::read(7, &byte, 0).value_or(-999), -EBADF);
    EXPECT_EQ(CapioWrite::write(7, "x", 0).value_or(-999), -EBADF);

    fd_table->add(8, path.native(), 0, 0, O_PATH, false);
    EXPECT_EQ(CapioRead::readv(8, &iov, 1).value_or(-999), -EBADF);
    EXPECT_EQ(CapioWrite::writev(8, &iov, 1).value_or(-999), -EBADF);
}

TEST_F(CapioOpenTest, ChmodRejectsNullPathname) {
    DISABLE_LOGGER();
    EXPECT_EQ(CapioMetadata::chmod(nullptr, 0600).value_or(-999), -EFAULT);
}

TEST_F(CapioOpenTest, ReadvValidatesIovecCountAndPointer) {
    DISABLE_LOGGER();
    const auto path = PathResolver::capioDir() / "readv_invalid";
    fd_table->add(3, path.native(), 0, 1, O_RDONLY, false);
    EXPECT_EQ(CapioRead::readv(3, nullptr, -1).value_or(-999), -EINVAL);
    EXPECT_EQ(CapioRead::readv(3, nullptr, 0).value_or(-999), 0);
    EXPECT_EQ(CapioRead::readv(3, nullptr, 1).value_or(-999), -EFAULT);
}

TEST_F(CapioOpenTest, FcntlLockRejectsInvalidWhence) {
    DISABLE_LOGGER();
    const auto path = PathResolver::capioDir() / "lock_whence";
    fd_table->add(3, path.native(), 0, 1, O_RDWR, false);
    struct flock lock{};
    lock.l_type   = F_WRLCK;
    lock.l_whence = 42;
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_SETLK, reinterpret_cast<long>(&lock)).value_or(-999),
              -EINVAL);
}

TEST_F(CapioOpenTest, RmdirAsksServerWhenPathIsNotInLocalTable) {
    DISABLE_LOGGER();
    const auto path = PathResolver::capioDir() / "remote_dir";
    ASSERT_FALSE(fd_table->containsPath(path));

    std::thread responder([this] {
        DISABLE_LOGGER();
        thread_context  = context;
        cache           = &context->getCache();
        client_requests = &context->getRequests();
        char request[CAPIO_REQ_MAX_SIZE];
        TestClientRequests::requests().read(request);
        off_t response = 1; // removed by server
        TestClientRequests::responses().write(&response);
    });

    const auto result = CapioDirectory::rmdir(path.native());
    responder.join();
    EXPECT_EQ(result.value_or(-999), 0);
}

TEST_F(CapioOpenTest, AppendWriteSeeksToEndBeforeWriting) {
    DISABLE_LOGGER();
    const auto path = PathResolver::capioDir() / "append_write";
    fd_table->add(3, path.native(), 0, 1, O_WRONLY | O_APPEND, false);
    fd_table->setOffset(3, 0);

    std::thread responder([this] {
        DISABLE_LOGGER();
        thread_context  = context;
        cache           = &context->getCache();
        client_requests = &context->getRequests();
        char request[CAPIO_REQ_MAX_SIZE];
        TestClientRequests::requests().read(request); // seekEnd
        struct stat st{};
        st.st_size = 1;
        TestClientRequests::responses().write(reinterpret_cast<const off_t *>(&st), sizeof(st));
        TestClientRequests::requests().read(request); // seek(fd, 1)
        off_t ok = 0;
        TestClientRequests::responses().write(&ok);
    });

    const auto result = CapioWrite::write(3, "B", 1);
    responder.join();
    EXPECT_EQ(result.value_or(-999), 1);
    EXPECT_EQ(fd_table->offset(3), 2);
}

TEST_F(CapioOpenTest, SeekHandlesOffsetsAndSparseRequests) {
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

TEST_F(CapioOpenTest, StatHandlesMetadataAndServerFailures) {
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

TEST_F(CapioOpenTest, AccessHandlesServerRepliesAndPathFallbacks) {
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

TEST_F(CapioOpenTest, DescriptorControlsAndDuplication) {
    DISABLE_LOGGER();
    MockSyscalls system_calls;
    const auto path = PathResolver::capioDir() / "descriptor";
    fd_table->add(3, path.native(), 0, 100, O_RDWR, false);

    struct flock lock{};
    EXPECT_EQ(CapioDescriptor::fcntlLock(3, F_SETLK, nullptr), -EFAULT);
    lock.l_whence = 42;
    EXPECT_EQ(CapioDescriptor::fcntlLock(3, F_SETLK, &lock), -EINVAL);
    lock.l_whence = SEEK_SET;
    lock.l_type   = 42;
    EXPECT_EQ(CapioDescriptor::fcntlLock(3, F_SETLK, &lock), -EINVAL);
    lock.l_type = F_WRLCK;
    EXPECT_EQ(CapioDescriptor::fcntlLock(3, F_SETLK, &lock), 0);
    lock.l_type = F_UNLCK;
    EXPECT_EQ(CapioDescriptor::fcntlLock(3, F_GETLK, &lock), -EINVAL);
    lock.l_type = F_WRLCK;
    EXPECT_EQ(CapioDescriptor::fcntlLock(3, F_GETLK, &lock), 0);
    EXPECT_EQ(lock.l_type, F_UNLCK);
    fd_table->setFlags(3, O_RDONLY);
    lock.l_type = F_WRLCK;
    EXPECT_EQ(CapioDescriptor::fcntlLock(3, F_SETLK, &lock), -EBADF);
    fd_table->setFlags(3, O_WRONLY);
    lock.l_type = F_RDLCK;
    EXPECT_EQ(CapioDescriptor::fcntlLock(3, F_SETLK, &lock), -EBADF);
#ifdef F_OFD_GETLK
    lock.l_pid = 1;
    EXPECT_EQ(CapioDescriptor::fcntlLock(3, F_OFD_SETLK, &lock), -EINVAL);
    lock.l_pid  = 0;
    lock.l_type = F_WRLCK;
    EXPECT_EQ(CapioDescriptor::fcntlLock(3, F_OFD_GETLK, &lock), 0);
#endif

    fd_table->setFlags(3, O_RDWR);
    system_calls.results[SYS_fcntl] = 0;
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_GETFD, 0).value_or(-999), 0);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_SETFD, FD_CLOEXEC).value_or(-999), 0);
    EXPECT_TRUE(fd_table->cloexec(3));
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_GETFL, 0).value_or(-999), O_RDWR);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_SETFL, O_APPEND | O_NONBLOCK).value_or(-999), 0);
    EXPECT_TRUE((fd_table->flags(3) & O_APPEND) != 0);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_GETOWN, 0).value_or(-999), 0);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_SETOWN, 0).value_or(-999), 0);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_GETLEASE, 0).value_or(-999), F_UNLCK);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_SETLEASE, F_UNLCK).value_or(-999), 0);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_SETLEASE, F_RDLCK).value_or(-999), -EAGAIN);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_SETLEASE, 42).value_or(-999), -EINVAL);
#ifdef F_NOTIFY
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_NOTIFY, 0).value_or(-999), -ENOTDIR);
    fd_table->setFlags(3, O_RDWR | O_DIRECTORY);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_NOTIFY, 0).value_or(-999), 0);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_NOTIFY, 1).value_or(-999), -EINVAL);
#endif
#ifdef F_DUPFD_QUERY
    fd_table->dup(3, 4, false);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_DUPFD_QUERY, 4).value_or(-999), 1);
    system_calls.results[SYS_fcntl] = -EBADF;
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_DUPFD_QUERY, 99).value_or(-999), -EBADF);
    system_calls.results[SYS_fcntl] = 0;
#endif
#ifdef F_GETPIPE_SZ
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_GETPIPE_SZ, 0).value_or(-999), -EBADF);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_SETPIPE_SZ, 0).value_or(-999), -EBADF);
#endif
#ifdef F_ADD_SEALS
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_ADD_SEALS, 0).value_or(-999), -EINVAL);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_GET_SEALS, 0).value_or(-999), -EINVAL);
#endif
#ifdef F_GET_RW_HINT
    uint64_t hint = RWH_WRITE_LIFE_MEDIUM;
    EXPECT_EQ(
        CapioDescriptor::fcntl(3, F_SET_RW_HINT, reinterpret_cast<long>(&hint)).value_or(-999), 0);
    hint = RWH_WRITE_LIFE_NOT_SET;
    EXPECT_EQ(
        CapioDescriptor::fcntl(3, F_GET_RW_HINT, reinterpret_cast<long>(&hint)).value_or(-999), 0);
    EXPECT_EQ(hint, RWH_WRITE_LIFE_MEDIUM);
    EXPECT_EQ(CapioDescriptor::fcntl(3, F_GET_RW_HINT, 0).value_or(-999), -EFAULT);
    hint = RWH_WRITE_LIFE_EXTREME + 1;
    EXPECT_EQ(
        CapioDescriptor::fcntl(3, F_SET_RW_HINT, reinterpret_cast<long>(&hint)).value_or(-999),
        -EINVAL);
#endif
    EXPECT_EQ(CapioDescriptor::fcntl(3, 0x7fff, 0).value_or(-999), -EINVAL);
    EXPECT_FALSE(CapioDescriptor::fcntl(99, F_GETFD, 0).has_value());

    system_calls.results[SYS_fcntl] = 5;
    auto result = withReplies(1, [](int) {}, [&] { return CapioDescriptor::fcntl(3, F_DUPFD, 5); });
    EXPECT_EQ(result.value_or(-999), 5);
    EXPECT_TRUE(fd_table->contains(5));
    system_calls.results[SYS_fcntl] = 6;
    result =
        withReplies(1, [](int) {}, [&] { return CapioDescriptor::fcntl(3, F_DUPFD_CLOEXEC, 6); });
    EXPECT_EQ(result.value_or(-999), 6);
    EXPECT_TRUE(fd_table->cloexec(6));

    fd_table->addObject(7, std::make_shared<TestObject>());
    system_calls.results[SYS_dup] = 8;
    EXPECT_EQ(CapioDescriptor::dup(7).value_or(-999), 8);
    EXPECT_TRUE(fd_table->contains(8));
    EXPECT_FALSE(CapioDescriptor::dup(99).has_value());

    fd_table->addObject(9, std::make_shared<TestObject>());
    system_calls.results[SYS_fcntl] = 0;
    system_calls.results[SYS_dup2]  = 9;
    EXPECT_EQ(CapioDescriptor::dupOnto(7, 9, 0, false).value_or(-999), 9);
    EXPECT_TRUE(fd_table->contains(9));
    EXPECT_FALSE(CapioDescriptor::dupOnto(7, 7, 0, false).has_value());
    EXPECT_FALSE(CapioDescriptor::dupOnto(99, 98, 0, false).has_value());
    system_calls.results[SYS_dup2] = -EBADF;
    EXPECT_EQ(CapioDescriptor::dupOnto(7, 10, 0, false).value_or(-999), -EBADF);
}

TEST_F(CapioOpenTest, SyscallAdapterHandlesKernelFallbacks) {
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

#endif // CAPIO_TEST_UNIT_POSIX_CAPIO_OPEN_HPP
