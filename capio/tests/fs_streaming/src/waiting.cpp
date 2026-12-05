#include "harness.hpp"

#include <sys/sendfile.h>

/*
 * Every call that hands out data of a committed file gets all of it, whatever the fire rule.
 */

/// @brief Run @p consumer on f, committed with "AAAABBBB", in update mode and in no_update mode.
/// Then @p check what it left.
template <typename Check> static void inBothModes(const AppBody consumer, const Check &check) {
    for (const char *mode : {"update", "no_update"}) {
        SCOPED_TRACE(mode);
        // A fresh directory: CAPIO-CL's token files would tell the next server f is committed
        CapioWorkflow workflow;
        workflow.startServer({{"f", "on_close", mode}});
        EXPECT_APP(workflow.run("prod", [] { EXPECT_TRUE(writeFile("f", "AAAABBBB")); }));
        EXPECT_APP(workflow.run("cons", consumer));
        check(workflow);
    }
}

static void inBothModes(const AppBody consumer) {
    inBothModes(consumer, [](const CapioWorkflow &) {});
}

/// @brief Run @p consumer, which copies f to ../copy, and compare the copy
static void copiesAll(const AppBody consumer) {
    inBothModes(consumer, [](const CapioWorkflow &workflow) {
        EXPECT_EQ(slurp(workflow.root / "copy"), "AAAABBBB");
    });
}

/// @brief Open f and ../copy, outside CAPIO_DIR, and move f to the copy with @p move until it
/// returns 0
template <typename Move> static void copyF(const Move &move) {
    const int in = open("f", O_RDONLY);
    ASSERT_NE(in, -1) << strerror(errno);
    const int out = open("../copy", O_CREAT | O_WRONLY | O_TRUNC, 0644);
    ASSERT_NE(out, -1) << strerror(errno);
    ssize_t count;
    while ((count = move(in, out)) > 0) {
    }
    EXPECT_EQ(count, 0) << strerror(errno);
    EXPECT_EQ(close(out), 0);
    EXPECT_EQ(close(in), 0);
}

TEST(FsWaitingTest, TestRead) {
    inBothModes([] { EXPECT_EQ(readFile("f"), "AAAABBBB"); });
}

TEST(FsWaitingTest, TestPread) {
    inBothModes([] {
        const int fd = open("f", O_RDONLY);
        ASSERT_NE(fd, -1);
        char buffer[8] = {};
        ASSERT_EQ(pread(fd, buffer, sizeof(buffer), 0), 8);
        EXPECT_EQ(std::string(buffer, sizeof(buffer)), "AAAABBBB");
        EXPECT_EQ(close(fd), 0);
    });
}

TEST(FsWaitingTest, TestSeekEnd) {
    inBothModes([] {
        const int fd = open("f", O_RDONLY);
        ASSERT_NE(fd, -1);
        EXPECT_EQ(lseek(fd, 0, SEEK_END), 8);
        EXPECT_EQ(close(fd), 0);
    });
}

TEST(FsWaitingTest, TestSeekData) {
    inBothModes([] {
        const int fd = open("f", O_RDONLY);
        ASSERT_NE(fd, -1);
        EXPECT_EQ(lseek(fd, 4, SEEK_DATA), 4);
        EXPECT_EQ(close(fd), 0);
    });
}

TEST(FsWaitingTest, TestCopyFileRange) {
    copiesAll([] {
        copyF([](const int in, const int out) {
            return copy_file_range(in, nullptr, out, nullptr, 1 << 30, 0);
        });
    });
}

TEST(FsWaitingTest, TestSendfile) {
    copiesAll([] {
        copyF([](const int in, const int out) { return sendfile(out, in, nullptr, 1 << 30); });
    });
}

TEST(FsWaitingTest, TestSplice) {
    copiesAll([] {
        static int channel[2];
        ASSERT_EQ(pipe(channel), 0);
        copyF([](const int in, const int out) {
            const ssize_t count = splice(in, nullptr, channel[1], nullptr, 4096, 0);
            return count > 0 ? splice(channel[0], nullptr, out, nullptr, count, 0) : count;
        });
    });
}

TEST(FsWaitingTest, TestWriterSeeksToItsEnd) {
    // fopen(..., "a") seeks to the end of a descriptor that is only for writing
    inBothModes([] {
        const int fd = open("f", O_WRONLY | O_APPEND);
        ASSERT_NE(fd, -1);
        EXPECT_EQ(lseek(fd, 0, SEEK_END), 8);
        EXPECT_EQ(close(fd), 0);
    });
}
