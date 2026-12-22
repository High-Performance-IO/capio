#include "harness.hpp"

#include <sys/syscall.h>

/*
 * on_close counts the closes of a producer, also of its copies of a descriptor, and the implicit
 * ones: the exit, close-on-exec, dup2 over the descriptor and close_range.
 */

/// @brief Create f and write "A" to it
/// @return the descriptor, still open
static int createWithA() {
    const int fd = open("f", O_CREAT | O_WRONLY | O_TRUNC, 0644);
    EXPECT_NE(fd, -1) << strerror(errno);
    EXPECT_EQ(write(fd, "A", 1), 1) << strerror(errno);
    return fd;
}

static void consumerReadsA() { EXPECT_EQ(readFile("f"), "A"); }

static void consumerReadsAB() { EXPECT_EQ(readFile("f"), "AB"); }

TEST(FsCloseTest, TestExitCounts) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] { createWithA(); }));
    EXPECT_APP(workflow.run("cons", consumerReadsA));
}

TEST(FsCloseTest, TestCopyOfADescriptorWrites) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] {
        const int fd   = createWithA();
        const int copy = dup(fd);
        ASSERT_NE(copy, -1);
        EXPECT_EQ(close(fd), 0);
        EXPECT_EQ(write(copy, "B", 1), 1);
        EXPECT_EQ(close(copy), 0);
    }));
    EXPECT_APP(workflow.run("cons", consumerReadsAB));
}

TEST(FsCloseTest, TestDup2OverTheDescriptorCounts) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] {
        const int fd      = createWithA();
        const int null_fd = open("/dev/null", O_RDONLY);
        ASSERT_NE(null_fd, -1);
        EXPECT_EQ(dup2(null_fd, fd), fd);
        EXPECT_EQ(close(null_fd), 0);
    }));
    EXPECT_APP(workflow.run("cons", consumerReadsA));
}

#ifdef SYS_close_range
TEST(FsCloseTest, TestCloseRangeCounts) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] {
        const int fd = createWithA();
        EXPECT_EQ(syscall(SYS_close_range, fd, fd, 0), 0);
    }));
    EXPECT_APP(workflow.run("cons", consumerReadsA));
}
#endif // SYS_close_range

// An application that execs must not have failed before: its failures would be lost with it. Hence
// the ASSERT_* before each exec.

TEST(FsCloseTest, TestCloseOnExecCounts) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] {
        const int fd = createWithA();
        ASSERT_EQ(fcntl(fd, F_SETFD, FD_CLOEXEC), 0);
        ASSERT_FALSE(testing::Test::HasFailure());
        execlp("true", "true", nullptr);
        ADD_FAILURE() << "exec: " << strerror(errno);
    }));
    EXPECT_APP(workflow.run("cons", consumerReadsA));
}

TEST(FsCloseTest, TestDescriptorKeptOverExecCounts) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] {
        createWithA();
        ASSERT_FALSE(testing::Test::HasFailure());
        execlp("true", "true", nullptr);
        ADD_FAILURE() << "exec: " << strerror(errno);
    }));
    EXPECT_APP(workflow.run("cons", consumerReadsA));
}

TEST(FsCloseTest, TestFailedExecKeepsTheDescriptor) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] {
        const int fd = createWithA();
        ASSERT_EQ(fcntl(fd, F_SETFD, FD_CLOEXEC), 0);
        EXPECT_EQ(execl("/no/such/program", "program", nullptr), -1);
        EXPECT_EQ(errno, ENOENT);
        EXPECT_EQ(write(fd, "B", 1), 1);
        EXPECT_EQ(close(fd), 0);
    }));
    EXPECT_APP(workflow.run("cons", consumerReadsAB));
}

TEST(FsCloseTest, TestCloseInAForkedChildCounts) {
    CapioWorkflow workflow;
    workflow.startServer({{"f", "on_close:2"}});
    EXPECT_APP(workflow.run("prod", [] {
        const int fd      = createWithA();
        const pid_t child = fork();
        if (child == 0) {
            _exit(close(fd) == 0 ? 0 : 1);
        }
        ASSERT_GT(child, 0);
        int status = 0;
        ASSERT_EQ(waitpid(child, &status, 0), child);
        EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "close in the child";
        EXPECT_EQ(write(fd, "B", 1), 1);
        EXPECT_EQ(close(fd), 0);
    }));
    EXPECT_APP(workflow.run("cons", consumerReadsAB));
}

TEST(FsCloseTest, TestAnotherThreadClosesADescriptorOfItsProcess) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}, {"g"}});
    EXPECT_APP(workflow.run("prod", [] {
        const int fd = createWithA();
        // The number of f is free again after the thread closes it, and g gets it
        std::thread([fd] { EXPECT_EQ(close(fd), 0); }).join();
        const int other = open("g", O_CREAT | O_WRONLY | O_TRUNC, 0644);
        ASSERT_NE(other, -1);
        EXPECT_EQ(write(other, "B", 1), 1);
    }));
    EXPECT_APP(workflow.run("cons", [] {
        EXPECT_EQ(readFile("f"), "A");
        EXPECT_EQ(readFile("g"), "B");
    }));
}
