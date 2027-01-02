#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>

#include <unistd.h>

#include "capiocl.hpp"
#include "capiocl/configuration.h"
#include "capiocl/engine.h"
#include "client-manager/manager.hpp"
#include "common/constants.hpp"
#include "storage/fs_manager.hpp"
#include "test_backend.hpp"
#include "utils/fs_root.hpp"
#include "utils/thread_manager.hpp"

extern capiocl::engine::Engine *capio_cl_engine;
extern ClientManager *client_manager;

namespace {

constexpr pid_t PRODUCER = 4242;

/// What the tests share: the state of a server, with a client of app "producer", in place of the
/// global one
struct FsState {
    capiocl::engine::Engine *previous_engine = capio_cl_engine;
    std::vector<pid_t> clients;
    std::unique_ptr<FsStorageManager> manager;

    FsState() {
        capio_cl_engine = new capiocl::engine::Engine(capiocl::configuration::CapioClConfiguration(
            {{"capiocl.monitor.mcast.enabled", "true"}, {"capiocl.monitor.mcast.delay_ms", "1"}}));
        addClient(PRODUCER, "producer");
        manager = std::make_unique<FsStorageManager>();
    }

    FsState(const FsState &)            = delete;
    FsState &operator=(const FsState &) = delete;

    ~FsState() {
        manager.reset();
        for (const auto tid : clients) {
            client_manager->removeClient(tid);
        }
        delete capio_cl_engine;
        capio_cl_engine = previous_engine;
    }

    void addClient(const pid_t tid, const std::string &app) {
        client_manager->registerClient(tid, app);
        clients.push_back(tid);
    }

    /// @brief Wait until no managed thread whose name starts with @p prefix remains.
    static bool waitForThread(const std::string &prefix) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        for (;;) {
            bool found = false;
            for (const auto &thread : thread_manager().running()) {
                if (thread.name.rfind(prefix, 0) == 0) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                return true;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    static void create(const std::string &path, const std::string &rule) {
        capio_cl_engine->newFile(path);
        capio_cl_engine->setCommitRule(path, rule);
        client_manager->registerProducedFile(PRODUCER, path);
    }
};

} // namespace

/* Closes and producers of the file system variant, on the server's side */

TEST(FsStreamingStateTest, TestSuccessfulCloseCommits) {
    FsState state;
    FsState::create("/fs_state/ok", capiocl::commitRules::ON_CLOSE);
    state.manager->closed(PRODUCER, "/fs_state/ok");
    EXPECT_TRUE(capio_cl_engine->isCommitted("/fs_state/ok"));
}

TEST(FsStreamingStateTest, TestFailedCloseNeverCommits) {
    FsState state;
    const std::string path = "/fs_state/failed";
    FsState::create(path, capiocl::commitRules::ON_CLOSE);
    state.manager->closeFailed(PRODUCER, path, ENOSPC);
    state.manager->closed(PRODUCER, path); // a later close that succeeds
    state.manager->commit(path);           // and the end of the producer
    EXPECT_FALSE(capio_cl_engine->isCommitted(path));
}

TEST(FsStreamingStateTest, TestAnAppProducesUntilItsLastClientExits) {
    FsState state;
    state.addClient(30, "app");
    state.addClient(31, "app");
    client_manager->registerProducedFile(30, "/fs_state/app_output");
    client_manager->removeClient(30);
    EXPECT_TRUE(client_manager->isProducer(31, "/fs_state/app_output"));
}

TEST(FsStreamingStateTest, TestCloseOfADescriptorClosesItsFile) {
    FsState state;
    const std::string path = "/fs_state/by_descriptor";
    FsState::create(path, capiocl::commitRules::ON_CLOSE);
    state.manager->addFileToPid(PRODUCER, 3, path);
    state.manager->closed(PRODUCER, PRODUCER, 3, 0);
    EXPECT_TRUE(capio_cl_engine->isCommitted(path));
    EXPECT_EQ(state.manager->getPath(PRODUCER, 3), "");
}

TEST(FsStreamingStateTest, TestAnotherThreadClosesADescriptorOfItsProcess) {
    FsState state;
    constexpr pid_t THREAD = PRODUCER + 1;
    const std::string path = "/fs_state/other_thread";
    state.addClient(THREAD, "producer");
    FsState::create(path, capiocl::commitRules::ON_CLOSE);
    state.manager->addFileToPid(PRODUCER, 3, path);
    state.manager->closed(THREAD, PRODUCER, 3, 0);
    EXPECT_TRUE(capio_cl_engine->isCommitted(path));
}

TEST(FsStreamingStateTest, TestCopyOfADescriptorOutlivesTheOriginal) {
    FsState state;
    const std::string path = "/fs_state/copy";
    state.manager->addFileToPid(PRODUCER, 3, path);
    state.manager->dup(PRODUCER, 3, 4);
    state.manager->closed(PRODUCER, PRODUCER, 3, 0);
    EXPECT_EQ(state.manager->getPath(PRODUCER, 4), path);
}

TEST(FsStreamingStateTest, TestReusedNumberNamesTheNewFile) {
    FsState state;
    state.manager->addFileToPid(PRODUCER, 3, "/fs_state/first");
    state.manager->closed(PRODUCER, PRODUCER, 3, 0);
    state.manager->addFileToPid(PRODUCER, 3, "/fs_state/second");
    EXPECT_EQ(state.manager->getPath(PRODUCER, 3), "/fs_state/second");
}

TEST(FsStreamingStateTest, TestProcessesHaveTheirOwnDescriptors) {
    FsState state;
    state.manager->addFileToPid(PRODUCER, 3, "/fs_state/parent");
    state.manager->addFileToPid(PRODUCER + 1, 3, "/fs_state/child");
    EXPECT_EQ(state.manager->getPath(PRODUCER, 3), "/fs_state/parent");
    EXPECT_EQ(state.manager->getPath(PRODUCER + 1, 3), "/fs_state/child");
}

TEST(FsStreamingStateTest, TestFailedCloseOfADescriptorNeverCommits) {
    FsState state;
    const std::string path = "/fs_state/failed_descriptor";
    FsState::create(path, capiocl::commitRules::ON_CLOSE);
    state.manager->addFileToPid(PRODUCER, 3, path);
    state.manager->closed(PRODUCER, PRODUCER, 3, EIO);
    state.manager->commit(path);
    EXPECT_FALSE(capio_cl_engine->isCommitted(path));
}

TEST(FsStreamingStateTest, TestCloseOfAnUnknownDescriptorDoesNothing) {
    FsState state;
    const std::string path = "/fs_state/unknown";
    FsState::create(path, capiocl::commitRules::ON_CLOSE);
    state.manager->closed(PRODUCER, PRODUCER, 9, 0);
    EXPECT_FALSE(capio_cl_engine->isCommitted(path));
}

TEST(FsStreamingStateTest, TestCreationAndReadinessChecksUseTheFileSystem) {
    FsState state;
    const auto directory = std::filesystem::temp_directory_path() /
                           ("capio_fs_manager_wait_" + std::to_string(::getpid()));
    std::filesystem::remove_all(directory);
    ASSERT_TRUE(std::filesystem::create_directory(directory));
    const auto path = directory / "data";

    std::thread creator([path] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        std::ofstream(path) << "abcd";
    });
    state.manager->waitForCreation(path);
    creator.join();
    ASSERT_TRUE(std::filesystem::exists(path));

    capio_cl_engine->setFireRule(path, capiocl::fireRules::NO_UPDATE);
    const auto readable = FsStorageManager::readable(path, 4);
    ASSERT_TRUE(readable.has_value());
    EXPECT_EQ(*readable, 4);
    EXPECT_EQ(FsStorageManager::readable(path, 5), std::nullopt);
    EXPECT_EQ(state.manager->waitForData(path, 4), 4);

    const auto committed = directory / "committed";
    capio_cl_engine->setCommitted(committed);
    EXPECT_EQ(state.manager->waitForData(committed, 1), -1);
    EXPECT_EQ(state.manager->waitForConsent(directory), 0);
    EXPECT_EQ(state.manager->waitForConsent(path), 1);

    std::filesystem::remove_all(directory);
}

TEST(FsStreamingStateTest, TestDirectoryCommitCountsVisibleEntries) {
    FsState state;
    const auto directory = std::filesystem::temp_directory_path() /
                           ("capio_fs_manager_entries_" + std::to_string(::getpid()));
    std::filesystem::remove_all(directory);
    ASSERT_TRUE(std::filesystem::create_directory(directory));
    const auto first  = directory / "first";
    const auto second = directory / "second";
    std::ofstream(first) << "data";
    std::ofstream(second) << "data";

    capio_cl_engine->newFile(directory);
    capio_cl_engine->setCommitRule(directory, capiocl::commitRules::ON_N_FILES);
    capio_cl_engine->setDirectoryFileCount(directory, 2);
    state.manager->noteNewEntry(first);
    state.manager->noteNewEntry(first);
    EXPECT_FALSE(capio_cl_engine->isCommitted(directory));
    state.manager->noteNewEntry(second);

    EXPECT_TRUE(capio_cl_engine->isCommitted(directory));
    state.manager->noteNewEntry(first); // a repeated notification after commit is ignored
    EXPECT_TRUE(capio_cl_engine->isCommitted(directory));
    std::filesystem::remove_all(directory);
}

TEST(FsStreamingStateTest, TestRenameMovesHistoryAndHandlesBoundaries) {
    FsState state;
    capio_cl_engine->setFile("/new/file");
    capio_cl_engine->setExclude("/new/file", false);
    capio_cl_engine->setFile("/incoming");
    capio_cl_engine->setExclude("/incoming", false);

    state.manager->addFileToPid(PRODUCER, 3, "/old/file");
    state.manager->rename(PRODUCER, "/old/file", true, "/new/file", true);
    EXPECT_EQ(state.manager->getPath(PRODUCER, 3), "/new/file");
    EXPECT_TRUE(client_manager->isProducer(PRODUCER, "/new/file"));

    state.manager->addFileToPid(PRODUCER, 4, "/old/other");
    state.manager->rename(PRODUCER, "/old", true, "/outside", false);
    EXPECT_TRUE(state.manager->getPath(PRODUCER, 4).empty());

    state.manager->rename(PRODUCER, "/outside-source", false, "/incoming", true);
    EXPECT_TRUE(client_manager->isProducer(PRODUCER, "/incoming"));
}

TEST(FsStreamingStateTest, TestCloseThresholdCountsInBackground) {
    FsState state;
    const std::string path = "/fs_state/two_closes";
    FsState::create(path, capiocl::commitRules::ON_CLOSE);
    capio_cl_engine->setCommitedCloseNumber(path, 2);

    state.manager->closed(PRODUCER, path);

    ASSERT_TRUE(FsState::waitForThread("count of "));
    EXPECT_FALSE(capio_cl_engine->isCommitted(path));
}

TEST(FsStreamingStateTest, TestDirectoryListingsStreamAndFinish) {
    FsState state;
    TestClient client(PRODUCER + 1);
    const auto virtual_directory = std::filesystem::temp_directory_path() /
                                   ("capio_fs_manager_listing_" + std::to_string(::getpid()));
    const auto real_directory    = fs_root().real(virtual_directory);
    std::filesystem::remove_all(real_directory);
    ASSERT_TRUE(std::filesystem::create_directories(real_directory));
    std::ofstream(real_directory / "visible") << "data";

    capio_cl_engine->newFile(virtual_directory);
    capio_cl_engine->setDirectory(virtual_directory);
    capio_cl_engine->setCommitRule(virtual_directory, capiocl::commitRules::ON_N_FILES);
    capio_cl_engine->setDirectoryFileCount(virtual_directory, 2);
    capio_cl_engine->setFireRule(virtual_directory, capiocl::fireRules::NO_UPDATE);
    state.manager->addFileToPid(client.tid, 3, virtual_directory);

    constexpr off64_t record = sizeof(linux_dirent64);
    state.manager->list(client.tid, client.tid, 3, 0, record);
    EXPECT_EQ(client.reply(), record);
    ASSERT_TRUE(FsState::waitForThread("listing of "));

    capio_cl_engine->setCommitted(virtual_directory);
    state.manager->list(client.tid, client.tid, 3, record, record);
    EXPECT_EQ(client.reply(), 2 * record);
    ASSERT_TRUE(FsState::waitForThread("listing of "));

    state.manager->list(client.tid, client.tid, 3, 2 * record, record);
    EXPECT_EQ(client.reply(), 3 * record);
    ASSERT_TRUE(FsState::waitForThread("listing of "));

    state.manager->list(client.tid, client.tid, 3, 3 * record, record);
    EXPECT_EQ(client.reply(), 3 * record);
    ASSERT_TRUE(FsState::waitForThread("listing of "));

    std::filesystem::remove_all(real_directory);
}
