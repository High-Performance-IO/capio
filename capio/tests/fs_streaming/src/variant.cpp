#include "harness.hpp"

TEST(FsStreamingTest, TestMemoryClientInAnFsWorkflowIsRefused) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(workflow.run("prod", [] { EXPECT_TRUE(writeFile("f", "A")); }));
    EXPECT_APP(refused(workflow.finish(workflow.start("cons", notRefused, memoryLibrary())),
                       "cannot be mixed"));
}

// Without CAPIO_DIR, either library passes every system call to the kernel and needs no server
// (#317): there is none here. The file is on disk even with the memory variant, which would keep a
// CAPIO file in the server.
TEST(FsStreamingTest, TestWithoutCapioDirNothingIsIntercepted) {
    for (const auto &library : {fsLibrary(), memoryLibrary()}) {
        SCOPED_TRACE(library);
        CapioWorkflow workflow;
        const auto app =
            workflow.startWithoutCapioDir([] { EXPECT_TRUE(writeFile("f", "AB")); }, library);
        EXPECT_APP(succeeded(workflow.finish(app)));
        EXPECT_EQ(slurp(workflow.work / "f"), "AB");
    }
}

TEST(FsStreamingTest, TestFsClientInAMemoryWorkflowIsRefused) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    EXPECT_APP(succeeded(workflow.finish(workflow.start("cons", [] {}, memoryLibrary()))));
    // Told at its handshake, before it does anything
    EXPECT_APP(refused(workflow.finish(workflow.start("prod", notRefused)), "cannot be mixed"));
}

TEST(FsStreamingTest, TestPreloadInitializationWithCapioDir) {
    for (const auto &library : {fsLibrary(), memoryLibrary()}) {
        SCOPED_TRACE(library);
        CapioWorkflow workflow;
        workflow.startServer({});
        EXPECT_APP(succeeded(workflow.finish(workflow.start("", [] {}, library))));
    }
}
