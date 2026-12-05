#include "harness.hpp"

constexpr int N_FILES = 20;

static std::string output(const int i) { return "out" + std::to_string(i); }

TEST(FsStreamingTest, TestCountedCloseCommits) {
    CapioWorkflow workflow;
    workflow.startServer({{"f", "on_close:2"}});
    EXPECT_APP(workflow.run("prod", [] {
        EXPECT_TRUE(writeFile("f", "AAAA"));
        EXPECT_TRUE(writeFile("f", "BBBB", O_WRONLY | O_APPEND));
    }));
    EXPECT_APP(workflow.run("cons", [] { EXPECT_EQ(readFile("f"), "AAAABBBB"); }));
}

TEST(FsStreamingTest, TestLaterServerKnowsOfTheCommit) {
    // Sequential steps: the server that saw the commit is gone when the consumer starts
    const std::vector<Stream> streams{{"f"}, {"g", "on_close:2"}};
    CapioWorkflow workflow;
    workflow.startServer(streams);
    EXPECT_APP(workflow.run("prod", [] {
        EXPECT_TRUE(writeFile("f", "AAAA"));
        EXPECT_TRUE(writeFile("g", "B"));
        EXPECT_TRUE(writeFile("g", "C", O_WRONLY | O_APPEND));
    }));
    workflow.stopServer();
    workflow.startServer(streams);
    EXPECT_APP(workflow.run("cons", [] {
        EXPECT_EQ(readFile("f"), "AAAA");
        EXPECT_EQ(readFile("g"), "BC");
    }));
}

TEST(FsStreamingTest, TestEachCloseCommitsItsFile) {
    std::vector<Stream> streams;
    for (int i = 0; i < N_FILES; ++i) {
        streams.push_back({output(i)});
    }
    CapioWorkflow workflow;
    workflow.startServer(streams);
    EXPECT_APP(workflow.run("prod", [] {
        for (int i = 0; i < N_FILES; ++i) {
            EXPECT_TRUE(writeFile(output(i), ""));
        }
    }));
    EXPECT_APP(workflow.run("cons", [] { EXPECT_EQ(readFile(output(N_FILES - 1)), ""); }));
}
