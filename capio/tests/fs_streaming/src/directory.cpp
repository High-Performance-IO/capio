#include "harness.hpp"

constexpr int N_ENTRIES = 1500;

/// @brief Make the directory d and, in it, the empty files @p names
static void makeDirectory(const Names &names) {
    ASSERT_EQ(mkdir("d", 0755), 0) << strerror(errno);
    for (const auto &name : names) {
        EXPECT_TRUE(writeFile("d/" + name, ""));
    }
}

static void produceAB() { makeDirectory({"a", "b"}); }

/// @brief The number of entries of d, listed, rewound and listed again
static void listTwice(const size_t expected) {
    DIR *dir = opendir("d");
    ASSERT_NE(dir, nullptr) << strerror(errno);
    EXPECT_EQ(readEntries(dir).size(), expected);
    rewinddir(dir);
    EXPECT_EQ(readEntries(dir).size(), expected);
    EXPECT_EQ(closedir(dir), 0);
}

TEST(FsStreamingTest, TestListingOfACommittedDirectory) {
    CapioWorkflow workflow;
    workflow.startServer({{"d", "on_n_files", "update", 3}});
    EXPECT_APP(workflow.run("prod", [] { makeDirectory({"a", "b", "c"}); }));
    EXPECT_APP(workflow.run("cons", [] { EXPECT_EQ(listDirectory("d"), Names({"a", "b", "c"})); }));
}

TEST(FsStreamingTest, TestCommitTokensAreNotEntries) {
    // The end of the producer commits d/a and d/b, which leaves their tokens in d
    CapioWorkflow workflow;
    workflow.startServer({{"d", "on_n_files", "update", 2}});
    EXPECT_APP(workflow.run("prod", produceAB));
    EXPECT_APP(workflow.run("cons", [] { EXPECT_EQ(listDirectory("d"), Names({"a", "b"})); }));
}

TEST(FsStreamingTest, TestScandirLists) {
    // It calls readdir inside glibc, where a hook of readdir would not see it
    CapioWorkflow workflow;
    workflow.startServer({{"d", "on_n_files", "no_update", 2}});
    EXPECT_APP(workflow.run("prod", produceAB));
    EXPECT_APP(workflow.run("cons", [] {
        struct dirent **entries = nullptr;
        const int count         = scandir("d", &entries, nullptr, alphasort);
        ASSERT_GE(count, 0) << strerror(errno);
        std::vector<std::string> names;
        for (int i = 0; i < count; ++i) {
            if (entries[i]->d_name[0] != '.') {
                names.emplace_back(entries[i]->d_name);
            }
            free(entries[i]);
        }
        free(entries);
        EXPECT_EQ(names, std::vector<std::string>({"a", "b"}));
    }));
}

TEST(FsStreamingTest, TestRenamedEntriesCount) {
    CapioWorkflow workflow;
    workflow.startServer({{"d", "on_n_files", "update", 1}});
    EXPECT_APP(workflow.run("prod", [] {
        ASSERT_EQ(mkdir("d", 0755), 0);
        EXPECT_TRUE(writeFile("t", ""));
        EXPECT_EQ(rename("t", "d/a"), 0);
    }));
    EXPECT_APP(workflow.run("cons", [] { EXPECT_EQ(listDirectory("d"), Names({"a"})); }));
}

TEST(FsStreamingTest, TestProducerListsWithoutWaiting) {
    CapioWorkflow workflow;
    workflow.startServer({{"d", "on_n_files", "update", 3}});
    EXPECT_APP(workflow.run("prod", [] {
        makeDirectory({"a"});
        EXPECT_EQ(listDirectory("d"), Names({"a"}));
    }));
}

TEST(FsStreamingTest, TestOtherDirectoriesListWithoutWaiting) {
    CapioWorkflow workflow;
    workflow.startServer({{"f"}});
    std::filesystem::create_directory(workflow.work / "plain");
    std::ofstream(workflow.work / "plain" / "x") << "x";
    EXPECT_APP(workflow.run("cons", [] {
        EXPECT_EQ(listDirectory("plain"), Names({"x"}));
        EXPECT_EQ(listDirectory(".").count("plain"), 1U);
    }));
}

TEST(FsStreamingTest, TestRewindListsAgain) {
    CapioWorkflow workflow;
    workflow.startServer({{"d", "on_n_files", "update", 2}});
    EXPECT_APP(workflow.run("prod", produceAB));
    EXPECT_APP(workflow.run("cons", [] { listTwice(2); }));
}

TEST(FsStreamingTest, TestSeekdirReturnsToAnEntry) {
    CapioWorkflow workflow;
    workflow.startServer({{"d", "on_n_files", "update", 2}});
    EXPECT_APP(workflow.run("prod", produceAB));
    EXPECT_APP(workflow.run("cons", [] {
        DIR *dir = opendir("d");
        ASSERT_NE(dir, nullptr);
        ASSERT_NE(readdir(dir), nullptr);
        const long position = telldir(dir);
        const auto *entry   = readdir(dir);
        ASSERT_NE(entry, nullptr);
        const std::string second = entry->d_name;
        seekdir(dir, position);
        entry = readdir(dir);
        ASSERT_NE(entry, nullptr);
        EXPECT_EQ(entry->d_name, second);
        EXPECT_EQ(closedir(dir), 0);
    }));
}

TEST(FsStreamingTest, TestManyEntriesSpanSeveralBuffers) {
    CapioWorkflow workflow;
    workflow.startServer({{"d", "on_n_files", "update", N_ENTRIES}});
    std::filesystem::create_directory(workflow.work / "d");
    for (int i = 0; i < N_ENTRIES; ++i) {
        std::ofstream(workflow.work / "d" /
                      ("a_rather_long_name_of_an_entry_" + std::to_string(i)));
    }
    EXPECT_APP(workflow.run("cons", [] { listTwice(N_ENTRIES); }));
}

/*
 * A reader that starts before the entries: in no_update mode it gets each one as it appears, in
 * update mode only once the directory has its N entries.
 */
TEST(FsStreamingTest, TestListingWaitsForTheEntriesOfAGrowingDirectory) {
    for (const char *mode : {"no_update", "update"}) {
        SCOPED_TRACE(mode);
        CapioWorkflow workflow;
        workflow.startServer({{"d", "on_n_files", mode, 2}});
        std::filesystem::create_directory(workflow.work / "d");
        const auto consumer =
            workflow.start("cons", [] { EXPECT_EQ(listDirectory("d"), Names({"a", "b"})); });
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        // Not by producer apps: the end of one commits its outputs, d among them
        std::ofstream(workflow.work / "d" / "a") << "a";
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        std::ofstream(workflow.work / "d" / "b") << "b";
        EXPECT_APP(succeeded(workflow.finish(consumer)));
    }
}
