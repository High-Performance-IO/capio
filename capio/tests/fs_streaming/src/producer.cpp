#include "harness.hpp"

/*
 * Who writes a file produces it, so that on_termination commits it when the writer ends: also
 * without O_CREAT.
 */
TEST(FsProducerTest, TestRewriteWithoutCreateCommits) {
    CapioWorkflow workflow;
    workflow.startServer({{"f", "on_termination"}});
    std::ofstream(workflow.work / "f") << "old";
    EXPECT_APP(workflow.run("prod", [] { EXPECT_TRUE(writeFile("f", "A", O_WRONLY | O_TRUNC)); }));
    EXPECT_APP(workflow.run("cons", [] { EXPECT_EQ(readFile("f"), "A"); }));
}
