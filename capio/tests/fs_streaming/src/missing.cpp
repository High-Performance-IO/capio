#include "harness.hpp"

TEST(FsStreamingTest, TestMissingUndeclaredPathFailsEachTime) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("cons", [] {
        struct stat info{};
        EXPECT_EQ(stat("cfg", &info), -1);
        EXPECT_EQ(errno, ENOENT);
        EXPECT_EQ(open("cfg", O_RDONLY), -1);
        EXPECT_EQ(errno, ENOENT);
        // Again after the open: a lookup must not turn the path into a declared one
        EXPECT_EQ(stat("cfg", &info), -1);
        EXPECT_EQ(errno, ENOENT);
        EXPECT_EQ(access("cfg", F_OK), -1);
        EXPECT_EQ(errno, ENOENT);
    }));
}

TEST(FsStreamingTest, TestMissingInputOfAnotherAppFails) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("bystander", [] {
        EXPECT_EQ(open("f", O_RDONLY), -1);
        EXPECT_EQ(errno, ENOENT);
    }));
}

TEST(FsStreamingTest, TestProducerDoesNotWaitForItsOutput) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] {
        struct stat info{};
        EXPECT_EQ(open("f", O_RDONLY), -1);
        EXPECT_EQ(errno, ENOENT);
        EXPECT_EQ(stat("f", &info), -1);
        EXPECT_EQ(errno, ENOENT);
    }));
}

TEST(FsStreamingTest, TestPathsAreNormalized) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] { EXPECT_TRUE(writeFile("f", "A")); }));
    EXPECT_APP(workflow.run(
        "cons", [] { EXPECT_EQ(readFile(std::string(std::getenv("CAPIO_DIR")) + "/./f"), "A"); }));
}
