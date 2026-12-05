#include <gtest/gtest.h>

#include <memory>

#include "capiocl.hpp"
#include "capiocl/configuration.h"
#include "capiocl/engine.h"
#include "client-manager/client_manager.hpp"
#include "common/constants.hpp"
#include "storage/fs_storage_manager.hpp"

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
