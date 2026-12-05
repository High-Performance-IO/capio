#include "harness.hpp"

/// A name longer than a request
static std::string longName() { return std::string(240, 'x'); }

TEST(FsStreamingTest, TestFailedWriteReportsItsError) {
    CapioWorkflow workflow;
    workflow.startServer({{"unused"}});
    std::ofstream(workflow.work / "f") << "data";
    EXPECT_APP(workflow.run("prod", [] {
        EXPECT_TRUE(writeFile("unused", ""));
        const int fd = open("unused", O_RDONLY);
        ASSERT_NE(fd, -1);
        EXPECT_EQ(write(fd, "x", 1), -1);
        EXPECT_EQ(errno, EBADF);
    }));
}

TEST(FsStreamingTest, TestFailedSeekReportsItsError) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] {
        const int fd = open("f", O_CREAT | O_WRONLY | O_TRUNC, 0644);
        ASSERT_NE(fd, -1);
        EXPECT_EQ(lseek(fd, -5, SEEK_SET), -1);
        EXPECT_EQ(errno, EINVAL);
        EXPECT_EQ(close(fd), 0);
    }));
}

TEST(FsStreamingTest, TestFailedExclusiveCreateReportsItsError) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] {
        EXPECT_TRUE(writeFile("f", ""));
        EXPECT_EQ(open("f", O_CREAT | O_EXCL | O_WRONLY, 0644), -1);
        EXPECT_EQ(errno, EEXIST);
    }));
}

TEST(FsStreamingTest, TestThreadDoesNotHang) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] {
        const int fd = open("f", O_CREAT | O_WRONLY | O_TRUNC, 0644);
        ASSERT_NE(fd, -1);
        std::thread([fd] { EXPECT_EQ(write(fd, "AAAA", 4), 4); }).join();
        EXPECT_EQ(close(fd), 0);
    }));
}

TEST(FsStreamingTest, TestPathWithSpaces) {
    CapioWorkflow workflow;
    workflow.startServer({{"a b"}, {"a"}});
    EXPECT_APP(workflow.run("prod", [] { EXPECT_TRUE(writeFile("a b", "AAAA")); }));
    EXPECT_APP(workflow.run("cons", [] { EXPECT_EQ(readFile("a b"), "AAAA"); }));
}

TEST(FsStreamingTest, TestPathLongerThanARequest) {
    CapioWorkflow workflow;
    workflow.startServer({{longName()}});
    EXPECT_APP(workflow.run("prod", [] { EXPECT_TRUE(writeFile(longName(), "AAAA")); }));
    EXPECT_APP(workflow.run("cons", [] { EXPECT_EQ(readFile(longName()), "AAAA"); }));
}

TEST(FsStreamingTest, TestCapioDirNeverWaits) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("cons", [] {
        struct stat info{};
        ASSERT_EQ(stat(std::getenv("CAPIO_DIR"), &info), 0);
        EXPECT_TRUE(S_ISDIR(info.st_mode));
    }));
}

TEST(FsStreamingTest, TestPlainDirectoryNeverWaits) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    std::filesystem::create_directory(workflow.work / "plain");
    EXPECT_APP(workflow.run("cons", [] {
        struct stat info{};
        ASSERT_EQ(stat("plain", &info), 0);
        EXPECT_TRUE(S_ISDIR(info.st_mode));
        // Twice: the first lookup is enough to make contains() true
        const int fd = open("plain", O_RDONLY);
        ASSERT_NE(fd, -1);
        ASSERT_EQ(stat("plain", &info), 0);
        EXPECT_TRUE(S_ISDIR(info.st_mode));
        EXPECT_EQ(close(fd), 0);
    }));
}
