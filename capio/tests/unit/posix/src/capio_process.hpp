#ifndef CAPIO_TEST_UNIT_POSIX_CAPIO_PROCESS_HPP
#define CAPIO_TEST_UNIT_POSIX_CAPIO_PROCESS_HPP

#include <gtest/gtest.h>

#include <cerrno>
#include <filesystem>
#include <set>
#include <string>
#include <thread>

#include <fcntl.h>
#include <linux/sched.h>
#include <semaphore.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "handlers/capio_descriptor.hpp"
#include "handlers/capio_metadata.hpp"
#include "handlers/capio_process.hpp"
#include "handlers/capio_read.hpp"
#include "handlers/capio_seek.hpp"
#include "handlers/capio_stat.hpp"
#include "handlers/capio_write.hpp"
#include "syscall/capio_syscall_adapter.hpp"
#include "syscall/interceptor.hpp"

#include "common/env.hpp"
#include "test_cache.hpp"
#include "test_client_requests.hpp"
#include "utils/common.hpp"
#include "utils/path_resolver.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

#include "file_descriptor_table.hpp" // MockSyscalls, forkKeepingCoverage, exitChild

/*
 * What a process leaves behind when it ends or execs. There is no server: the tests read back the
 * requests the client sent.
 */
class CapioProcessTest : public testing::Test, protected CapioProcess {
  protected:
    // Only an entry of the CAPIO descriptor table: never open
    static constexpr int CLOSED_FD = 1003;

    sem_t *requests_available = nullptr;
    std::filesystem::path file;
    int open_fd       = -1;
    long requests_tid = 0;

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
        static long next_tid      = 3500;
        const long tid            = next_tid++;
        requests_tid              = tid;
        thread_context            = new ThreadContext(tid);
        cache                     = &thread_context->getCache();
        client_requests           = &thread_context->getRequests();
        const std::string channel = get_capio_workflow_name() + SHM_SEM_ELEMS + SHM_COMM_CHAN_NAME;
        requests_available        = sem_open(channel.c_str(), 0);
        ASSERT_NE(requests_available, SEM_FAILED);

        for (const int fd : fd_table->fds()) {
            fd_table->remove(fd);
        }
        file    = std::filesystem::temp_directory_path() /
                  ("capio_process_" + std::to_string(getpid()) + "_" + std::to_string(tid));
        open_fd = open(file.c_str(), O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0600);
        ASSERT_NE(open_fd, -1);
        fd_table->add(open_fd, file, 0, 0, O_WRONLY, false);
    }

    void TearDown() override {
        for (const int fd : fd_table->fds()) {
            fd_table->remove(fd);
        }
        close(open_fd);
        sem_close(requests_available);
        delete thread_context;
        thread_context  = nullptr;
        cache           = nullptr;
        client_requests = nullptr;
        std::filesystem::remove(file);
    }

    int pendingRequests() const {
        int value = 0;
        sem_getvalue(requests_available, &value);
        return value;
    }

    static std::string nextRequest() {
        char request[CAPIO_REQ_MAX_SIZE];
        TestClientRequests::requests().read(request);
        return request;
    }

    static std::string closeRequest(const long tid, const int fd) {
        char request[CAPIO_REQ_MAX_SIZE];
        sprintf(request, "%04d %ld %d %ld", CAPIO_REQUEST_CLOSE, tid, fd, 0L);
        return request;
    }

    static std::string exitRequest(const long tid) {
        char request[CAPIO_REQ_MAX_SIZE];
        sprintf(request, "%04d %ld", CAPIO_REQUEST_EXIT_GROUP, tid);
        return request;
    }
};

TEST_F(CapioProcessTest, exitGroupTellsTheServer) {
    EXPECT_EQ(CapioSyscallAdapter::exitGroup(0, 0, 0, 0, 0, 0), CAPIO_TO_KERNEL);

    ASSERT_EQ(pendingRequests(), 1);
    EXPECT_EQ(nextRequest(), exitRequest(requests_tid));
}

TEST_F(CapioProcessTest, closeAllFsAnnouncesTheCloseOfEveryDescriptor) {
    closeAllFs();

    ASSERT_EQ(pendingRequests(), 1);
    EXPECT_EQ(nextRequest(), closeRequest(requests_tid, open_fd));
    // the kernel closes the descriptor itself, at the exit
    EXPECT_NE(fcntl(open_fd, F_GETFD), -1);
}

TEST_F(CapioProcessTest, aProcessWithOneThreadIsAtItsLastOne) {
    const pid_t child = forkKeepingCoverage();
    ASSERT_NE(child, -1);
    if (child == 0) {
        exitChild(isLastThreadFs() ? 0 : 1);
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

TEST_F(CapioProcessTest, aProcessWithTwoThreadsIsNotAtItsLastOne) {
    std::thread other([] { EXPECT_FALSE(isLastThreadFs()); });
    other.join();
}

TEST_F(CapioProcessTest, withoutProcTheThreadIsNotTakenForTheLastOne) {
    MockSyscalls mock;
    mock.results[SYS_newfstatat] = -ENOENT;
    EXPECT_FALSE(isLastThreadFs());
}

TEST_F(CapioProcessTest, execveSavesTheDescriptorsThatAreStillOpen) {
    fd_table->add(CLOSED_FD, "/capio/closed", 0, 0, O_RDONLY, false);
    const auto snapshot = SHM_SNAPSHOT_PREFIX + std::to_string(getpid());

    EXPECT_EQ(CapioProcess::execve(), CAPIO_TO_KERNEL);

    EXPECT_FALSE(fd_table->contains(CLOSED_FD));
    ASSERT_TRUE(fd_table->contains(open_fd));
    EXPECT_TRUE(fd_table->cloexec(open_fd));
    EXPECT_TRUE(std::filesystem::exists(snapshot));
    std::filesystem::remove(snapshot);
}

// The handler of pthread_atfork, run by the child of a fork in the FS variant
TEST_F(CapioProcessTest, theChildOfAForkAnnouncesItsDescriptors) {
    ProcessState::announceInheritedDescriptorsFs();

    ASSERT_EQ(pendingRequests(), 1);
    char expected[CAPIO_REQ_MAX_SIZE];
    sprintf(expected, "%04d %ld %d %d %s", CAPIO_REQUEST_CREATE_FS, requests_tid, open_fd,
            CAPIO_FS_NOT_PRODUCED, PathResolver::virtualPath(file).c_str());
    EXPECT_EQ(nextRequest(), expected);
}

// An object that is not a file has no path to tell the server
TEST_F(CapioProcessTest, theChildOfAForkDoesNotAnnounceWhatIsNotAFile) {
    fd_table->addObject(CLOSED_FD + 1, std::make_shared<TestObject>());
    ProcessState::announceInheritedDescriptorsFs();

    ASSERT_EQ(pendingRequests(), 1);
    char expected[CAPIO_REQ_MAX_SIZE];
    sprintf(expected, "%04d %ld %d %d %s", CAPIO_REQUEST_CREATE_FS, requests_tid, open_fd,
            CAPIO_FS_NOT_PRODUCED, PathResolver::virtualPath(file).c_str());
    EXPECT_EQ(nextRequest(), expected);
}

// The calls on files are for CAPIO files only: another object is left to the kernel
TEST_F(CapioProcessTest, theCallsOnFilesLeaveWhatIsNotAFileToTheKernel) {
    const int object_fd = CLOSED_FD + 2;
    fd_table->addObject(object_fd, std::make_shared<TestObject>());
    char buffer[8] = {};
    struct stat st{};

    EXPECT_EQ(CapioRead::read(object_fd, buffer, sizeof(buffer)), CAPIO_TO_KERNEL);
    EXPECT_EQ(CapioWrite::write(object_fd, buffer, sizeof(buffer)), CAPIO_TO_KERNEL);
    EXPECT_EQ(CapioSeek::lseek(object_fd, 0, SEEK_SET), CAPIO_TO_KERNEL);
    EXPECT_EQ(CapioStat::fstat(object_fd, &st), CAPIO_TO_KERNEL);
    EXPECT_EQ(CapioMetadata::fchmod(object_fd, 0600), CAPIO_TO_KERNEL);
#ifdef F_GET_RW_HINT
    uint64_t hint = 0;
    EXPECT_EQ(CapioDescriptor::fcntl(object_fd, F_GET_RW_HINT, reinterpret_cast<long>(&hint)),
              CAPIO_TO_KERNEL);
#endif
    EXPECT_EQ(pendingRequests(), 0);

    // The descriptor calls are for every object
    EXPECT_EQ(CapioDescriptor::fcntl(object_fd, F_GETFL, 0), O_RDWR);
    EXPECT_EQ(CapioDescriptor::fcntl(object_fd, F_GETFD, 0), FD_CLOEXEC);
    fd_table->remove(object_fd);
}

// What makes a process, and what a thread: a thread is made outside of fork(), with no lock held
TEST(CapioProcessKindTest, AClonedThreadIsNotAProcess) {
    constexpr long thread_flags = CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD;
    EXPECT_TRUE(Interceptor::isThread(SYS_clone, thread_flags));
    EXPECT_FALSE(Interceptor::createsProcess(SYS_clone, thread_flags));
    EXPECT_FALSE(Interceptor::isThread(SYS_clone, SIGCHLD));
    EXPECT_TRUE(Interceptor::createsProcess(SYS_clone, SIGCHLD));
    EXPECT_FALSE(Interceptor::isThread(SYS_read, thread_flags));
    EXPECT_FALSE(Interceptor::createsProcess(SYS_read, SIGCHLD));
}

#ifdef SYS_clone3
TEST(CapioProcessKindTest, Clone3IsAThreadOrAProcessByItsFlags) {
    struct clone_args thread{};
    thread.flags = CLONE_VM | CLONE_THREAD;
    struct clone_args process{};
    process.flags = SIGCHLD;
    EXPECT_TRUE(Interceptor::isThread(SYS_clone3, reinterpret_cast<long>(&thread)));
    EXPECT_FALSE(Interceptor::createsProcess(SYS_clone3, reinterpret_cast<long>(&thread)));
    EXPECT_FALSE(Interceptor::isThread(SYS_clone3, reinterpret_cast<long>(&process)));
    EXPECT_TRUE(Interceptor::createsProcess(SYS_clone3, reinterpret_cast<long>(&process)));
    // Without arguments the kernel gives EFAULT: nothing is made, and nothing is a thread
    EXPECT_FALSE(Interceptor::isThread(SYS_clone3, 0));
    EXPECT_TRUE(Interceptor::createsProcess(SYS_clone3, 0));
}
#endif

#ifdef SYS_fork
TEST(CapioProcessKindTest, ForkMakesAProcess) {
    EXPECT_TRUE(Interceptor::createsProcess(SYS_fork, 0));
    EXPECT_FALSE(Interceptor::isThread(SYS_fork, 0));
}
#endif

#ifdef SYS_vfork
TEST(CapioProcessKindTest, VforkMakesAProcess) {
    EXPECT_TRUE(Interceptor::createsProcess(SYS_vfork, 0));
}
#endif

#endif // CAPIO_TEST_UNIT_POSIX_CAPIO_PROCESS_HPP
