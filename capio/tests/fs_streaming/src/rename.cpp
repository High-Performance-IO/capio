#include "harness.hpp"

/// A name so long that the two names of a rename do not fit in one request
static std::string longName() { return std::string(200, 'x'); }

static void consumerReadsAAAA() { EXPECT_EQ(readFile("f"), "AAAA"); }

TEST(FsStreamingTest, TestTemporaryNameThenRenameCommits) {
    CapioWorkflow workflow;
    workflow.startServer({{"f", "on_termination"}});
    EXPECT_APP(workflow.run("prod", [] {
        EXPECT_TRUE(writeFile("f.tmp", "AAAA"));
        EXPECT_EQ(rename("f.tmp", "f"), 0);
    }));
    EXPECT_APP(workflow.run("cons", consumerReadsAAAA));
}

TEST(FsStreamingTest, TestRenameCarriesTheCountOfCloses) {
    CapioWorkflow workflow;
    workflow.startServer({{"f", "on_close:2"}});
    EXPECT_APP(workflow.run("prod", [] {
        EXPECT_TRUE(writeFile("f.tmp", "A"));
        EXPECT_TRUE(writeFile("f.tmp", "B", O_WRONLY | O_APPEND));
        EXPECT_EQ(rename("f.tmp", "f"), 0);
    }));
    EXPECT_APP(workflow.run("cons", [] { EXPECT_EQ(readFile("f"), "AB"); }));
}

TEST(FsStreamingTest, TestRenameByAnotherProcessKeepsTheHistory) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] { EXPECT_TRUE(writeFile("f.tmp", "A")); }));
    EXPECT_APP(workflow.run("prod", [] { EXPECT_EQ(rename("f.tmp", "f"), 0); }));
    EXPECT_APP(workflow.run("cons", [] { EXPECT_EQ(readFile("f"), "A"); }));
}

TEST(FsStreamingTest, TestRenameOfADirectoryCarriesItsFiles) {
    CapioWorkflow workflow;
    workflow.startServer({{"out/f"}});
    EXPECT_APP(workflow.run("prod", [] {
        ASSERT_EQ(mkdir("out.tmp", 0755), 0);
        EXPECT_TRUE(writeFile("out.tmp/f", "A"));
        EXPECT_EQ(rename("out.tmp", "out"), 0);
    }));
    EXPECT_APP(workflow.run("cons", [] { EXPECT_EQ(readFile("out/f"), "A"); }));
}

TEST(FsStreamingTest, TestMoveFromOutsideIsOneClose) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    std::ofstream(workflow.root / "outside") << "AAAA";
    EXPECT_APP(workflow.run("prod", [] { EXPECT_EQ(rename("../outside", "f"), 0); }));
    EXPECT_APP(workflow.run("cons", consumerReadsAAAA));
}

TEST(FsStreamingTest, TestFailedRenameChangesNothing) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] {
        EXPECT_EQ(rename("missing", "f"), -1);
        EXPECT_EQ(errno, ENOENT);
    }));
}

// Both names go in one request, which is longer than one: it is sent in pieces
TEST(FsStreamingTest, TestRenameBetweenLongNamesCommits) {
    CapioWorkflow workflow;
    workflow.startServer({{longName(), "on_termination"}});
    EXPECT_APP(workflow.run("prod", [] {
        EXPECT_TRUE(writeFile(longName() + ".tmp", "AAAA"));
        EXPECT_EQ(rename((longName() + ".tmp").c_str(), longName().c_str()), 0);
    }));
    EXPECT_APP(workflow.run("cons", [] { EXPECT_EQ(readFile(longName()), "AAAA"); }));
}
