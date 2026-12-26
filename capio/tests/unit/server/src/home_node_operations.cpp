#include <gtest/gtest.h>

#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "capiocl.hpp"
#include "capiocl/configuration.h"
#include "capiocl/engine.h"
#include "common/dirent.hpp"
#include "remote/handlers/location.hpp"
#include "remote/home_node_service.hpp"
#include "remote/remote_replies.hpp"
#include "storage/manager.hpp"
#include "test_backend.hpp"
#include "utils/common.hpp"

#include "handlers.hpp"

extern StorageManager *storage_manager;
extern HomeNodeService *home_node_service;
extern capiocl::engine::Engine *capio_cl_engine;

namespace {

// Node names that sort before and after any host name
constexpr auto EARLIER = "!peer";
constexpr auto LATER   = "~peer";

/// @brief This server and two others, whose requests the tests write by hand
class PeersRecordingBackend : public RecordingBackend {
  public:
    const std::set<std::string> get_nodes() override { return {node_name, EARLIER, LATER}; }
};

} // namespace

/*
 * Unlink and rename of files held by another server, and files with more than one producer. There
 * is one server here: the others are the recording backend.
 */
class HomeNodeOperationsTest : public testing::Test {
  protected:
    static constexpr pid_t TID = 6262;
    static constexpr int FD    = 11;
    PeersRecordingBackend recording;
    ScopedTestBackend scoped{&recording};
    TestClient client{TID};
    std::string dir;
    std::string path;
    std::string other;
    bool had_root = false;

    void SetUp() override {
        static int run = 0;
        dir            = "/home operations " + std::to_string(run++);
        path           = dir + "/file";
        other          = dir + "/other";
        had_root       = storage_manager->tryGet("/").has_value();
        storage_manager->createDirectory(TID, dir);
    }

    void TearDown() override {
        std::vector<std::string> files = {path, other, dir};
        if (!had_root) {
            files.emplace_back("/"); // created with dir: later tests expect the storage as it was
        }
        for (const auto &file : files) {
            if (storage_manager->tryGet(file)) {
                storage_manager->remove(file);
            }
            for (const auto &home :
                 {backend->get_node_name(), std::string(EARLIER), std::string(LATER)}) {
                home_node_service->forget(file, home);
            }
        }
    }

    /// @brief A file this server created, holding @p data
    static CapioFile &produce(const std::string &file, const std::string &data) {
        CapioFile &c_file = storage_manager->addFile(file, 0);
        c_file.createBuffer(file, true);
        c_file.read(std::string_view(data), 0);
        register_written_data(TID, file, c_file, 0, static_cast<off64_t>(data.size()));
        return c_file;
    }

    /// @brief How many entries of the directory are called @p name
    int entries(const std::string &name) const {
        const CapioFile &c_file = storage_manager->get(dir);
        int count               = 0;
        for (off64_t offset = 0; offset < c_file.getStoredSize();
             offset += sizeof(linux_dirent64)) {
            linux_dirent64 entry{};
            c_file.copyData(offset, reinterpret_cast<char *>(&entry), sizeof(entry));
            count += name == entry.d_name ? 1 : 0;
        }
        return count;
    }

    /// @brief The first request sent with @p code, if any
    std::optional<std::pair<std::string, std::string>> sent(const std::string &code) {
        for (size_t i = 0; i < recording.count(); ++i) {
            if (const auto message = recording.message(i); message->first.rfind(code, 0) == 0) {
                return message;
            }
        }
        return std::nullopt;
    }

    static RemoteRequest from(const std::string &source, const std::string &message) {
        return {message, source};
    }

    std::string tid() const { return std::to_string(TID); }

    /// @brief The number of a request to LATER that the client waits on
    std::string expected_id() const {
        return std::to_string(
            remote_replies->expect(TID, LATER, RemoteReplies::ReplyFormat::NUMBER).value());
    }
};

/// A close is counted once: on_close:2 commits the file at the second close, and not at the first
TEST_F(HomeNodeOperationsTest, EveryCloseOfAProducerIsCountedOnce) {
    capio_cl_engine->setCommitRule(path, capiocl::commitRules::ON_CLOSE);
    capio_cl_engine->setCommitedCloseNumber(path, 2);
    produce(path, "data");
    client_manager->registerProducedFile(TID, path);

    storage_manager->addFileToTid(TID, FD, path, 0);
    handle_close(TID, FD);
    EXPECT_FALSE(storage_manager->get(path).isCommitted());

    storage_manager->addFileToTid(TID, FD, path, 0);
    handle_close(TID, FD);
    EXPECT_TRUE(storage_manager->get(path).isCommitted());
    EXPECT_FALSE(sent("0015 ").has_value()) << "this server is the home";
}

TEST_F(HomeNodeOperationsTest, TheHomeIsToldOfTheCloseOfAProducer) {
    home_node_service->learn(path, LATER);
    storage_manager->addFile(path, 0);
    client_manager->registerProducedFile(TID, path);
    storage_manager->addFileToTid(TID, FD, path, 0);

    handle_close(TID, FD);

    const auto request = sent("0015 ");
    ASSERT_TRUE(request.has_value());
    EXPECT_EQ(request->first, "0015 " + path);
    EXPECT_EQ(request->second, LATER);
}

TEST_F(HomeNodeOperationsTest, AnUnlinkOfARemoteFileIsSentToItsHome) {
    home_node_service->learn(path, LATER);
    unlink_handler((tid() + " " + path).c_str());

    const auto request = sent("0010 ");
    ASSERT_TRUE(request.has_value());
    EXPECT_EQ(request->first, "0010 " + request_number(request->first) + " " + path);
    EXPECT_EQ(request->second, LATER);
    EXPECT_EQ(client.reply(std::chrono::milliseconds(100)), std::nullopt);

    remote_unlink_reply_handler(
        from(LATER, "0011 " + request_number(request->first) + " 0 " + path));
    EXPECT_EQ(client.reply(), 0);
}

TEST_F(HomeNodeOperationsTest, AMalformedUnlinkReplyAnswersTheClientThatTheFileIsNotThere) {
    home_node_service->learn(path, LATER);
    unlink_handler((tid() + " " + path).c_str());

    const auto request = sent("0010 ");
    ASSERT_TRUE(request.has_value());
    remote_unlink_reply_handler(
        from(LATER, "0011 " + request_number(request->first) + " not-a-result"));
    EXPECT_EQ(client.reply(), -1);
}

TEST_F(HomeNodeOperationsTest, AMalformedRenameReplyAnswersTheClientThatTheFileIsNotThere) {
    remote_rename_reply_handler(from(LATER, "0013 " + expected_id() + " 0 not-a-size"));
    EXPECT_EQ(client.reply(), 1);

    remote_rename_reply_handler(from(LATER, "0013 " + expected_id() + " 0 99 short"));
    EXPECT_EQ(client.reply(), 1);
}

TEST_F(HomeNodeOperationsTest, TheHomeUnlinksTheFileAndAnswers) {
    produce(path, "data");
    ASSERT_EQ(entries("file"), 1);

    remote_unlink_handler(from(LATER, "0010 77 " + path));

    EXPECT_FALSE(storage_manager->tryGet(path).has_value());
    EXPECT_EQ(home_node_service->getHome(path), std::nullopt);
    EXPECT_EQ(entries("file"), 0);
    EXPECT_TRUE(sent("0007 " + path).has_value());
    const auto reply = sent("0011 ");
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->first, "0011 77 0 " + path);
    EXPECT_EQ(reply->second, LATER);
}

TEST_F(HomeNodeOperationsTest, AServerThatIsNotTheHomeRefusesToUnlink) {
    remote_unlink_handler(from(LATER, "0010 77 " + path));
    const auto reply = sent("0011 ");
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->first, "0011 77 -1 " + path);
}

TEST_F(HomeNodeOperationsTest, ARenameOfARemoteFileIsSentToItsHome) {
    home_node_service->learn(path, LATER);
    handle_rename(TID, path, other);

    const auto request = sent("0012 ");
    ASSERT_TRUE(request.has_value());
    const std::string names = std::to_string(path.size()) + " " + path + other;
    EXPECT_EQ(request->first, "0012 " + request_number(request->first) + " " + names);
    EXPECT_EQ(request->second, LATER);

    remote_rename_reply_handler(
        from(LATER, "0013 " + request_number(request->first) + " 0 " + names));
    EXPECT_EQ(client.reply(), 0);
}

TEST_F(HomeNodeOperationsTest, TheHomeRenamesTheFileListsItAndAnnouncesIt) {
    produce(path, "data");
    const std::string names = std::to_string(path.size()) + " " + path + other;

    remote_rename_handler(from(LATER, "0012 77 " + names));

    EXPECT_FALSE(storage_manager->tryGet(path).has_value());
    ASSERT_TRUE(storage_manager->tryGet(other).has_value());
    EXPECT_EQ(home_node_service->getHome(other), backend->get_node_name());
    EXPECT_EQ(entries("file"), 0);
    EXPECT_EQ(entries("other"), 1);
    EXPECT_TRUE(sent("0007 " + path).has_value());
    EXPECT_TRUE(sent("0006 " + other).has_value());
    const auto reply = sent("0013 ");
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->first, "0013 77 0 " + names);
}

TEST_F(HomeNodeOperationsTest, ARenameOntoAFileReplacesIt) {
    produce(path, "new");
    produce(other, "replaced data");

    handle_rename(TID, path, other);

    EXPECT_EQ(client.reply(), 0);
    ASSERT_TRUE(storage_manager->tryGet(other).has_value());
    EXPECT_EQ(storage_manager->get(other).getStoredSize(), 3);
    EXPECT_EQ(entries("other"), 1);
}

TEST_F(HomeNodeOperationsTest, ARenameOntoARemoteFileUnlinksItThere) {
    produce(path, "new");
    home_node_service->learn(other, LATER);

    handle_rename(TID, path, other);

    EXPECT_EQ(client.reply(), 0);
    EXPECT_EQ(home_node_service->getHome(other), backend->get_node_name());
    const auto request = sent("0010 ");
    ASSERT_TRUE(request.has_value());
    EXPECT_EQ(request->first, "0010 -1 " + other);
    EXPECT_EQ(request->second, LATER);
}

TEST_F(HomeNodeOperationsTest, ARemovalByTheHomeDropsWhatThisServerKeptOfTheFile) {
    home_node_service->learn(path, LATER);
    storage_manager->addFile(path, 0);

    remote_location_forget_handler(from(LATER, "0007 " + path));

    EXPECT_FALSE(storage_manager->tryGet(path).has_value());
}

TEST_F(HomeNodeOperationsTest, SeveralProducersOfAFileListItOnce) {
    CapioFile &c_file = produce(path, "data");
    register_written_data(TID, path, c_file, 4, 4);
    storage_manager->updateDirectory(TID, path);
    EXPECT_EQ(entries("file"), 1);
}

TEST_F(HomeNodeOperationsTest, AProducerOnAnotherServerThanTheHomeSendsItTheData) {
    home_node_service->learn(path, LATER);

    produce(path, "data");

    EXPECT_EQ(home_node_service->getHome(path), LATER);
    EXPECT_EQ(entries("file"), 0);
    EXPECT_FALSE(sent("0006 " + path).has_value());
    const auto write = sent("0014 ");
    ASSERT_TRUE(write.has_value());
    EXPECT_EQ(write->first, "0014 0 4 " + path);
    EXPECT_EQ(write->second, LATER);
    EXPECT_EQ(recording.file(0), "data");
}

TEST_F(HomeNodeOperationsTest, ACreateOnAnotherServerThanTheHomeAsksTheHomeToCreateIt) {
    home_node_service->learn(path, LATER);
    CapioFile &c_file = storage_manager->addFile(path, 0);

    c_file.create();

    const auto create = sent("0016 ");
    ASSERT_TRUE(create.has_value());
    EXPECT_EQ(create->first, "0016 " + path);
    EXPECT_EQ(create->second, LATER);
    EXPECT_FALSE(sent("0014 ").has_value());
}

TEST_F(HomeNodeOperationsTest, TheHomeCreatesAFileAnotherServerCreated) {
    remote_create_handler(from(LATER, "0016 " + path));

    ASSERT_TRUE(storage_manager->tryGet(path).has_value());
    EXPECT_EQ(home_node_service->getHome(path), backend->get_node_name());
    EXPECT_EQ(entries("file"), 1);
}

TEST_F(HomeNodeOperationsTest, AFileWithAManualHomeIsSentThere) {
    capio_cl_engine->setHomeNodePolicy(path, LATER);

    produce(path, "data");

    EXPECT_EQ(home_node_service->getHome(path), LATER);
    EXPECT_EQ(entries("file"), 0);
    ASSERT_TRUE(sent("0014 ").has_value());
    EXPECT_EQ(sent("0014 ")->second, LATER);
}

TEST_F(HomeNodeOperationsTest, TheDesignatedNodeHoldsAFileProducedElsewhere) {
    // An engine that spreads the commits: the default one of the tests has no monitor
    struct SpreadingEngine {
        capiocl::engine::Engine *previous = capio_cl_engine;
        SpreadingEngine() {
            capio_cl_engine =
                new capiocl::engine::Engine(capiocl::configuration::CapioClConfiguration(
                    {{"capiocl.monitor.mcast.enabled", "true"},
                     {"capiocl.monitor.mcast.delay_ms", "1"}}));
        }
        ~SpreadingEngine() {
            delete capio_cl_engine;
            capio_cl_engine = previous;
        }
    } spreading;
    capio_cl_engine->setHomeNodePolicy(path, backend->get_node_name());
    recording.incoming_file = "data";
    storage_manager->addFile(path, 0); // empty: the default initial size is large for a test

    remote_write_handler(from(LATER, "0014 0 4 " + path));

    ASSERT_TRUE(storage_manager->tryGet(path).has_value());
    EXPECT_EQ(storage_manager->get(path).getStoredSize(), 4);
    EXPECT_EQ(home_node_service->getHome(path), backend->get_node_name());
    EXPECT_EQ(entries("file"), 1);
    EXPECT_TRUE(sent("0006 " + path).has_value());

    capio_cl_engine->setCommitted(path); // what the producer's server does on termination
    for (int i = 0; i < 50 && !storage_manager->get(path).isCommitted(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    EXPECT_TRUE(storage_manager->get(path).isCommitted());
}

TEST_F(HomeNodeOperationsTest, AnUnconnectedDesignatedNodeLeavesTheFileHere) {
    capio_cl_engine->setHomeNodePolicy(path, "not a server");
    HomeNodeService impatient{std::chrono::milliseconds(20), std::chrono::milliseconds(20)};

    EXPECT_TRUE(impatient.claimHome(path));
}

TEST_F(HomeNodeOperationsTest, OfTwoServersThatCreatedAFileTheFirstByNameKeepsIt) {
    produce(path, "data");

    remote_location_announce_handler(from(LATER, "0006 " + path));
    EXPECT_EQ(home_node_service->getHome(path), backend->get_node_name());
    EXPECT_EQ(entries("file"), 1);

    remote_location_announce_handler(from(EARLIER, "0006 " + path));
    EXPECT_EQ(home_node_service->getHome(path), EARLIER);
    EXPECT_EQ(entries("file"), 0);
    ASSERT_TRUE(sent("0014 0 4 " + path).has_value()); // the new home gets what was written here
}
