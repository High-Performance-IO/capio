#include "harness.hpp"

// Without -r, the server streams through the CAPIO_DIR of its first FS client, and refuses an FS
// client with another one
TEST(FsStreamingTest, TestFirstClientGivesTheDirectory) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}}, false);
    EXPECT_APP(workflow.run("prod", [] { EXPECT_TRUE(writeFile("f", "AB")); }));
    EXPECT_APP(workflow.run("cons", [] { EXPECT_EQ(readFile("f"), "AB"); }));
    EXPECT_NE(slurp(workflow.root / "server.log").find("No -r given"), std::string::npos);

    const auto other = workflow.start("cons", notRefused, fsLibrary(), workflow.root / "other");
    EXPECT_APP(refused(workflow.finish(other), "Fix CAPIO_DIR"));
}

TEST(FsStreamingTest, TestClientWithAnotherDirectoryThanTheRootIsRefused) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    const auto other = workflow.start("prod", notRefused, fsLibrary(), workflow.root / "other");
    EXPECT_APP(refused(workflow.finish(other), "Fix CAPIO_DIR"));
}

// Paths are virtual: "f" in one CAPIO_DIR is "f" in any other, as on two nodes that mount the same
// directory at different places. Memory clients may each have their own CAPIO_DIR, which need not
// exist.
TEST(FsStreamingTest, TestMemoryClientsWithDifferentDirectoriesShareFiles) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}}, false);
    const auto producer = workflow.start(
        "prod", [] { EXPECT_TRUE(writeFile("f", "AB")); }, memoryLibrary(),
        workflow.root / "mount_a");
    EXPECT_APP(succeeded(workflow.finish(producer)));
    const auto consumer = workflow.start(
        "cons", [] { EXPECT_EQ(readFile("f"), "AB"); }, memoryLibrary(), workflow.root / "mount_b");
    EXPECT_APP(succeeded(workflow.finish(consumer)));
    // Nothing reached the disk: there is no -r, and no FS client gave a directory
    EXPECT_FALSE(std::filesystem::exists(workflow.root / "mount_a" / "f"));
}
