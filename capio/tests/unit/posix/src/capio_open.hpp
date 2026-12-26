#ifndef CAPIO_TEST_UNIT_POSIX_CAPIO_OPEN_HPP
#define CAPIO_TEST_UNIT_POSIX_CAPIO_OPEN_HPP

#include <gtest/gtest.h>

#include "calf/SyscallLogger.h"
#include "common/constants.hpp"
#include "common/env.hpp"

#include <chrono>
#include <dirent.h>
#include <fcntl.h>
#include <sys/uio.h>
#include <thread>
#include <unistd.h>

#include "file_descriptor_table.hpp"
#include "handlers/capio_descriptor.hpp"
#include "handlers/capio_directory.hpp"
#include "handlers/capio_metadata.hpp"
#include "handlers/capio_open.hpp"
#include "handlers/capio_read.hpp"
#include "handlers/capio_write.hpp"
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

#endif // CAPIO_TEST_UNIT_POSIX_CAPIO_OPEN_HPP
