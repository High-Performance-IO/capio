#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "capiocl.hpp"
#include "capiocl/engine.h"
#include "common/dirent.hpp"
#include "remote/handlers/location.hpp"
#include "remote/handlers/read.hpp"
#include "remote/handlers/stat.hpp"
#include "remote/home_node_service.hpp"
#include "remote/remote_replies.hpp"
#include "storage/file/remote.hpp"
#include "storage/manager.hpp"
#include "test_backend.hpp"

#include "handlers.hpp"

extern StorageManager *storage_manager;
extern HomeNodeService *home_node_service;
extern capiocl::engine::Engine *capio_cl_engine;

/*
 * Reads, stats and listings of a file whose home is another server, "peer", or whose home is not
 * known yet. There is one server here: the other one is the recording backend, and the home is
 * what learn() says, as when the peer announces the file.
 */
class RemoteHomeTest : public testing::Test {
  protected:
    static constexpr pid_t TID = 6161;
    static constexpr int FD    = 9;
    static constexpr auto PEER = "peer";
    RecordingBackend recording;
    ScopedTestBackend scoped{&recording};
    TestClient client{TID};
    std::string path;

    void SetUp() override {
        static int run = 0;
        path           = std::string("/remote home/") +
                         testing::UnitTest::GetInstance()->current_test_info()->name() + " " +
                         std::to_string(run++);
    }

    void TearDown() override {
        if (const auto c_file = storage_manager->tryGet(path)) {
            c_file->get().setCommitted(); // releases the threads still waiting on the file
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            storage_manager->removeFromTid(TID, FD);
            storage_manager->remove(path);
        }
        home_node_service->forget(path, PEER);
        home_node_service->forget(path, backend->get_node_name());
    }

    /// @brief A file open by the client at @p offset, holding @p data as far as this server knows
    CapioFile &open_file(const std::string &data, const off64_t offset, const bool directory) {
        CapioFile &c_file =
            directory ? storage_manager->addDirectory(path) : storage_manager->addFile(path, 0);
        c_file.createBuffer(path, false);
        if (!data.empty()) {
            c_file.read(std::string_view(data), 0);
        }
        storage_manager->addFileToTid(TID, FD, path, offset);
        return c_file;
    }

    /// @brief The request a read of @p count bytes from @p offset sends to the home
    std::string read_request(const std::string &id, const off64_t count, const off64_t offset,
                             const bool getdents) const {
        return "0000 " + id + " " + std::to_string(FD) + " " + std::to_string(count) + " " +
               std::to_string(offset) + " " + (getdents ? "1 " : "0 ") + path;
    }

    static std::string dirent_named(const char *name) {
        linux_dirent64 entry{};
        entry.d_reclen = sizeof(linux_dirent64);
        std::strcpy(entry.d_name, name);
        return {reinterpret_cast<const char *>(&entry), sizeof(entry)};
    }
};

TEST_F(RemoteHomeTest, RemoteStatAndAttributeRequestsUseTheWireFormat) {
    struct stat st{};
    st.st_size = 4;
    st.st_mode = S_IFREG | 0600;
    st.st_uid  = getuid();
    st.st_gid  = getgid();
    serve_remote_stat_request(path, 7, st, PEER);
    const auto stat_request = recording.message(0);
    ASSERT_TRUE(stat_request.has_value());
    EXPECT_EQ(stat_request->second, PEER);
    EXPECT_EQ(stat_request->first.substr(0, 4), "0003");
    EXPECT_NE(stat_request->first.find(" 7 4 "), std::string::npos);
    EXPECT_EQ(stat_request->first.substr(stat_request->first.size() - path.size()), path);

    open_file("", 0, false);
    home_node_service->learn(path, PEER);
    auto &file = storage_manager->get(path);
    file.setAttributes(0600, getuid(), getgid());
    file.commitOnTermination();
    EXPECT_TRUE(file.isCommitted());

    const auto attribute_request = recording.message(1);
    ASSERT_TRUE(attribute_request.has_value());
    EXPECT_EQ(attribute_request->second, PEER);
    EXPECT_NE(attribute_request->first.find(path), std::string::npos);
}

TEST_F(RemoteHomeTest, AReadOfDataThisServerHasIsServedHere) {
    open_file("0123456789", 2, false);
    home_node_service->learn(path, PEER);
    handle_read(TID, FD, 4);
    EXPECT_EQ(client.reply(), 2 + 4);
    EXPECT_EQ(storage_manager->getFileOffset(TID, FD), 2 + 4);
    EXPECT_EQ(recording.count(), 0);
}

TEST_F(RemoteHomeTest, AReadOfACommittedFileEntirelyHereIsALocalRead) {
    CapioFile &c_file = open_file("0123", 0, false);
    c_file.setRealFileSize(4);
    c_file.setCommitted();
    home_node_service->learn(path, PEER);
    handle_read(TID, FD, 10); // past the end: the local read answers with what there is
    EXPECT_EQ(client.reply(), 4);
    EXPECT_EQ(recording.count(), 0);
}

TEST_F(RemoteHomeTest, AReadOfDataThisServerLacksIsAskedOfTheHome) {
    open_file("01", 0, false);
    home_node_service->learn(path, PEER);
    handle_read(TID, FD, 8);
    const auto sent = recording.message(0);
    ASSERT_TRUE(sent.has_value());
    EXPECT_EQ(sent->first, read_request(request_number(sent->first), 8, 0, false));
    EXPECT_EQ(sent->second, PEER);
}

TEST_F(RemoteHomeTest, AReadOfAFileWithNoKnownHomeWaitsForIt) {
    open_file("01", 0, false);
    handle_read(TID, FD, 8);
    EXPECT_EQ(recording.message(0, std::chrono::milliseconds(100)), std::nullopt);
    home_node_service->learn(path, PEER); // as when the peer announces it
    const auto sent = recording.message(0);
    ASSERT_TRUE(sent.has_value());
    EXPECT_EQ(sent->first, read_request(request_number(sent->first), 8, 0, false));
}

TEST_F(RemoteHomeTest, AReadOfAFileThatTurnsOutToBeHereIsALocalRead) {
    CapioFile &c_file = open_file("0123", 0, false);
    c_file.setCommitted();
    handle_read(TID, FD, 4);
    EXPECT_EQ(client.reply(std::chrono::milliseconds(100)), std::nullopt);
    home_node_service->setHome(path);
    EXPECT_EQ(client.reply(), 4);
    EXPECT_EQ(recording.count(), 0);
}

/// A read commits the copy kept here, but brings neither the type nor the attributes of the file
TEST_F(RemoteHomeTest, AStatOfACommittedFileOfThePeerIsAskedOfThePeer) {
    CapioFile &c_file = open_file("0123", 0, false);
    c_file.setCommitted();
    home_node_service->learn(path, PEER);
    reply_stat(TID, path);
    const auto sent = recording.message(0);
    ASSERT_TRUE(sent.has_value());
    EXPECT_EQ(sent->first, "0002 " + request_number(sent->first) + " " + path);
    EXPECT_EQ(sent->second, PEER);

    const std::string mode = std::to_string(S_IFREG | 0755);
    remote_stat_reply_handler(
        {"0003 " + request_number(sent->first) + " 9 " + mode + " 7 8 0 0 0 " + path,
         std::string(PEER)});
    const auto statbuf = client.statReply();
    ASSERT_TRUE(statbuf.has_value());
    EXPECT_EQ(statbuf->st_size, 9);
    EXPECT_EQ(statbuf->st_mode, static_cast<mode_t>(S_IFREG | 0755));
}

/// A path that is read while it is written is a directory for the clients of every server
TEST_F(RemoteHomeTest, AStatOfAFirableDirectoryOfThePeerIsAskedOfThePeer) {
    capio_cl_engine->setFireRule(path, capiocl::fireRules::NO_UPDATE);
    home_node_service->learn(path, PEER);
    reply_stat(TID, path);
    const auto sent = recording.message(0);
    ASSERT_TRUE(sent.has_value());
    EXPECT_EQ(sent->second, PEER);

    const std::string mode = std::to_string(S_IFDIR | 0700);
    remote_stat_reply_handler(
        {"0003 " + request_number(sent->first) + " 4096 " + mode + " 7 8 0 0 0 " + path,
         std::string(PEER)});
    const auto statbuf = client.statReply();
    ASSERT_TRUE(statbuf.has_value());
    EXPECT_EQ(statbuf->st_mode, static_cast<mode_t>(S_IFDIR | 0700));
}

TEST_F(RemoteHomeTest, AStatByAProducerOfAFileOfThePeerIsAnsweredHere) {
    open_file("0123", 0, false);
    home_node_service->learn(path, PEER);
    client_manager->registerProducedFile(TID, path);
    reply_stat(TID, path);
    const auto statbuf = client.statReply();
    ASSERT_TRUE(statbuf.has_value());
    EXPECT_EQ(statbuf->st_size, 4);
    EXPECT_EQ(recording.count(), 0);
}

TEST_F(RemoteHomeTest, AStatOfAFileOfThePeerBeingWrittenIsAskedOfThePeer) {
    open_file("01", 0, false);
    home_node_service->learn(path, PEER);
    reply_stat(TID, path);
    const auto sent = recording.message(0);
    ASSERT_TRUE(sent.has_value());
    EXPECT_EQ(sent->first, "0002 " + request_number(sent->first) + " " + path);
    EXPECT_EQ(sent->second, PEER);
}

TEST_F(RemoteHomeTest, AStatOfAFileWithNoKnownHomeWaitsForIt) {
    open_file("01", 0, false);
    reply_stat(TID, path);
    EXPECT_EQ(client.reply(std::chrono::milliseconds(100)), std::nullopt);
    home_node_service->learn(path, PEER);
    const auto sent = recording.message(0);
    ASSERT_TRUE(sent.has_value());
    EXPECT_EQ(sent->first, "0002 " + request_number(sent->first) + " " + path);
}

TEST_F(RemoteHomeTest, AStatOfAFileThatTurnsOutToBeHereIsAnsweredHere) {
    open_file("012", 0, false);
    reply_stat(TID, path);
    EXPECT_EQ(client.reply(std::chrono::milliseconds(100)), std::nullopt);
    home_node_service->setHome(path);
    const auto statbuf = client.statReply();
    ASSERT_TRUE(statbuf.has_value());
    EXPECT_EQ(statbuf->st_size, 3);
    EXPECT_EQ(statbuf->st_mode, static_cast<mode_t>(S_IFREG | 0644)); // never changed
    EXPECT_EQ(statbuf->st_uid, getuid());
    EXPECT_EQ(statbuf->st_gid, getgid());
}

TEST_F(RemoteHomeTest, AStatOfAFileItsProducerHasNotCreatedFails) {
    std::string app_name = client_manager->getAppName(TID);
    capio_cl_engine->addProducer(path, app_name); // the path is new to every test
    reply_stat(TID, path);
    const auto statbuf = client.statReply();
    ASSERT_TRUE(statbuf.has_value());
    EXPECT_EQ(statbuf->st_size, -1);
}

TEST_F(RemoteHomeTest, AListingOfEntriesThisServerHasIsServedHere) {
    const std::string entries = dirent_named("a") + dirent_named("b");
    open_file(entries, 0, true);
    home_node_service->learn(path, PEER);
    handle_getdents(TID, FD, static_cast<off64_t>(entries.size()));
    EXPECT_EQ(client.reply(), static_cast<off64_t>(entries.size()));
    EXPECT_EQ(recording.count(), 0);
}

TEST_F(RemoteHomeTest, AListingOfACommittedDirectoryEntirelyHereIsServedHere) {
    const std::string entries = dirent_named("a");
    CapioFile &c_file         = open_file(entries, 0, true);
    c_file.setRealFileSize(static_cast<off64_t>(entries.size()));
    c_file.setCommitted();
    home_node_service->learn(path, PEER);
    handle_getdents(TID, FD, 10 * sizeof(linux_dirent64));
    EXPECT_EQ(client.reply(), static_cast<off64_t>(entries.size()));
    EXPECT_EQ(storage_manager->getFileOffset(TID, FD), static_cast<off64_t>(entries.size()));
}

TEST_F(RemoteHomeTest, AListingOfEntriesThisServerLacksIsAskedOfTheHome) {
    open_file("", 0, true);
    home_node_service->learn(path, PEER);
    handle_getdents(TID, FD, sizeof(linux_dirent64));
    const auto sent = recording.message(0);
    ASSERT_TRUE(sent.has_value());
    EXPECT_EQ(sent->first,
              read_request(request_number(sent->first), sizeof(linux_dirent64), 0, true));
}

TEST_F(RemoteHomeTest, AListingOfADirectoryWithNoKnownHomeWaitsForIt) {
    open_file("", 0, true);
    handle_getdents(TID, FD, sizeof(linux_dirent64));
    EXPECT_EQ(recording.message(0, std::chrono::milliseconds(100)), std::nullopt);
    home_node_service->learn(path, PEER);
    const auto sent = recording.message(0);
    ASSERT_TRUE(sent.has_value());
    EXPECT_EQ(sent->first,
              read_request(request_number(sent->first), sizeof(linux_dirent64), 0, true));
}

TEST_F(RemoteHomeTest, AListingOfADirectoryThatTurnsOutToBeHereIsServedHere) {
    const std::string entries = dirent_named("a");
    open_file(entries, 0, true);
    handle_getdents(TID, FD, static_cast<off64_t>(entries.size()));
    EXPECT_EQ(client.reply(std::chrono::milliseconds(100)), std::nullopt);
    home_node_service->setHome(path);
    EXPECT_EQ(client.reply(), static_cast<off64_t>(entries.size()));
}

TEST_F(RemoteHomeTest, AReadThatWaitsForAServerThatIsLostFails) {
    open_file("01", 0, false);
    home_node_service->learn(path, PEER);
    handle_read(TID, FD, 8);
    const auto sent = recording.message(0);
    ASSERT_TRUE(sent.has_value());

    remote_replies->serverLost("another");
    EXPECT_EQ(client.reply(std::chrono::milliseconds(100)), std::nullopt);
    remote_replies->serverLost(PEER);
    EXPECT_EQ(client.reply(), CAPIO_REPLY_SERVER_LOST);

    // The server comes back and answers: the client does not wait for it any more, but the data
    // is received
    recording.incoming_file = "01234567";
    remote_read_reply_handler(
        {"0001 " + request_number(sent->first) + " " + std::to_string(FD) + " 8 8 8 1 0",
         std::string(PEER)});
    EXPECT_EQ(client.reply(std::chrono::milliseconds(100)), std::nullopt);
    EXPECT_EQ(storage_manager->getFileOffset(TID, FD), 0);
    EXPECT_EQ(recording.received, 1);
}

TEST_F(RemoteHomeTest, AStatThatWaitsForAServerThatIsLostFails) {
    open_file("01", 0, false);
    home_node_service->learn(path, PEER);
    reply_stat(TID, path);
    const auto sent = recording.message(0);
    ASSERT_TRUE(sent.has_value());

    remote_replies->serverLost(PEER);
    const auto statbuf = client.statReply();
    ASSERT_TRUE(statbuf.has_value());
    EXPECT_EQ(statbuf->st_size, CAPIO_REPLY_SERVER_LOST);

    remote_stat_reply_handler(
        {"0003 " + request_number(sent->first) + " 2 33188 7 8 0 0 0 " + path, std::string(PEER)});
    EXPECT_EQ(client.reply(std::chrono::milliseconds(100)), std::nullopt);
}

TEST_F(RemoteHomeTest, ARequestToAServerAlreadyLostFailsAtOnceAndIsNotSent) {
    open_file("01", 0, false);
    home_node_service->learn(path, PEER);
    recording.lost_server = PEER;
    handle_read(TID, FD, 8);
    EXPECT_EQ(client.reply(), CAPIO_REPLY_SERVER_LOST);
    reply_stat(TID, path);
    const auto statbuf = client.statReply();
    ASSERT_TRUE(statbuf.has_value());
    EXPECT_EQ(statbuf->st_size, CAPIO_REPLY_SERVER_LOST);
    unlink_handler((std::to_string(TID) + " " + path).c_str());
    EXPECT_EQ(client.reply(), CAPIO_REPLY_SERVER_LOST);
    const std::filesystem::path remote_path = path;
    CapioRemoteFile(remote_path, PEER).truncate(TID);
    EXPECT_EQ(client.reply(), CAPIO_REPLY_SERVER_LOST);
    handle_rename(TID, path, path + " new");
    EXPECT_EQ(client.reply(), CAPIO_REPLY_SERVER_LOST);
    EXPECT_EQ(recording.count(), 0);

    // It is back: it still is the home of the file
    recording.lost_server.clear();
    handle_read(TID, FD, 8);
    EXPECT_TRUE(recording.message(0).has_value());
}

TEST_F(RemoteHomeTest, AClientThatLeavesIsNotAnsweredWhenTheServerIsLost) {
    constexpr pid_t LEAVING = TID + 1;
    int id;
    {
        TestClient leaving(LEAVING);
        const auto expected =
            remote_replies->expect(LEAVING, PEER, RemoteReplies::ReplyFormat::NUMBER);
        ASSERT_TRUE(expected.has_value());
        id = *expected;
    }
    TestClient successor(LEAVING); // another process with the same id
    remote_replies->serverLost(PEER);
    EXPECT_EQ(successor.reply(std::chrono::milliseconds(100)), std::nullopt);
    EXPECT_EQ(remote_replies->arrived(id), std::nullopt);
}

/*
 * The memory variant's rename requests: "tid old_size old_pathnew_path", the new name missing when
 * the file leaves CAPIO_DIR.
 */
class RenameHandlerTest : public RemoteHomeTest {
  protected:
    std::string request(const std::string &old_path, const std::string &new_path) const {
        return std::to_string(TID) + " " + std::to_string(old_path.size()) + " " + old_path +
               new_path;
    }
};

TEST_F(RenameHandlerTest, AFileThatLeavesCapioDirKeepsItsDescriptors) {
    open_file("0123", 0, false);
    home_node_service->setHome(path);
    rename_handler(request(path, "").c_str());
    EXPECT_EQ(client.reply(), 0);
    EXPECT_FALSE(storage_manager->tryGet(path).has_value());
    EXPECT_EQ(home_node_service->getHome(path), std::nullopt);
    // The descriptor still names the file, under a name no virtual path has
    EXPECT_EQ(storage_manager->getPath(TID, FD).native().rfind("left:", 0), 0);
    EXPECT_EQ(storage_manager->get(TID, FD).getStoredSize(), 4);
    storage_manager->remove(storage_manager->getPath(TID, FD)); // closes the descriptor too
}

TEST_F(RenameHandlerTest, ARenameOfAFileTheServerDoesNotHaveFails) {
    rename_handler(request(path, "").c_str());
    EXPECT_EQ(client.reply(), 1);
    rename_handler(request(path, path + " new").c_str());
    EXPECT_EQ(client.reply(), 1);
}

TEST_F(RenameHandlerTest, MalformedRequestsAreIgnored) {
    rename_handler("not a request");
    rename_handler((std::to_string(TID) + " 100 short").c_str()); // the names are cut
    EXPECT_EQ(client.reply(std::chrono::milliseconds(100)), std::nullopt);
}

TEST_F(RemoteHomeTest, TruncateRequestEmptiesTheHomeFile) {
    auto &file = open_file("abcdef", 0, false);
    home_node_service->setHome(path);
    const auto message = server_request(CAPIO_SERVER_REQUEST_TRUNCATE, path, 77);
    remote_truncate_handler({message, std::string(PEER)});

    EXPECT_EQ(file.getFileSize(), 0);
    const auto reply = recording.message(0);
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(std::stoi(reply->first.substr(0, 4)), CAPIO_SERVER_REQUEST_TRUNCATE_REPLY);
}

TEST_F(RemoteHomeTest, TruncateOfAFileHeldByThePeerIsForwarded) {
    open_file("abcdef", 0, false);
    home_node_service->learn(path, PEER);
    truncate_handler((std::to_string(TID) + " " + std::to_string(FD)).c_str());

    const auto sent = recording.message(0);
    ASSERT_TRUE(sent.has_value());
    EXPECT_EQ(sent->second, PEER);
    EXPECT_EQ(std::stoi(sent->first.substr(0, 4)), CAPIO_SERVER_REQUEST_TRUNCATE);

    const auto message =
        server_request(CAPIO_SERVER_REQUEST_TRUNCATE_REPLY, path, request_number(sent->first), 0);
    remote_truncate_reply_handler({message, std::string(PEER)});
    EXPECT_EQ(client.reply(), 0);
}

TEST_F(RemoteHomeTest, AListingOfAFirableDirectoryWaitsForMoreEntries) {
    capio_cl_engine->setFireRule(path, capiocl::fireRules::NO_UPDATE);
    open_file("", 0, true);
    home_node_service->learn(path, backend->get_node_name());

    handle_getdents(TID, FD, sizeof(linux_dirent64));
    EXPECT_EQ(client.reply(std::chrono::milliseconds(100)), std::nullopt);

    storage_manager->updateDirectory(TID, path + "/a");
    EXPECT_EQ(client.reply(), static_cast<off64_t>(sizeof(linux_dirent64)));
    EXPECT_EQ(storage_manager->getFileOffset(TID, FD),
              static_cast<off64_t>(sizeof(linux_dirent64)));
}

TEST_F(RemoteHomeTest, ACommittedDirectoryWaitUsesTheCompatibilityWrapper) {
    CapioFile &c_file = open_file("", 0, true);
    c_file.setCommitted();

    wait_for_dirent_data(sizeof(linux_dirent64), TID, FD, 1, c_file);

    EXPECT_EQ(client.reply(), 0);
}

TEST_F(RemoteHomeTest, ADirectoryWaitRejectsAClearedDescriptorPath) {
    open_file("", 0, true);
    auto guarded_file = storage_manager->createFileGuard(path);
    ASSERT_TRUE(guarded_file.has_value());

    storage_manager->rename(path, "");
    storage_manager->get("").setCommitted();
    wait_for_dirent_data(sizeof(linux_dirent64), TID, FD, 1, path, *guarded_file);

    EXPECT_EQ(client.reply(), CAPIO_REPLY_BAD_DESCRIPTOR);
    storage_manager->rename("", path);
    storage_manager->remove(path);
}

TEST_F(RemoteHomeTest, ADirectoryWaitRejectsAFileRenamedAway) {
    open_file("", 0, true);
    auto guarded_file = storage_manager->createFileGuard(path);
    ASSERT_TRUE(guarded_file.has_value());
    const std::string renamed = path + " renamed";

    storage_manager->rename(path, renamed);
    storage_manager->get(renamed).setCommitted();
    wait_for_dirent_data(sizeof(linux_dirent64), TID, FD, 1, path, *guarded_file);

    EXPECT_EQ(client.reply(), CAPIO_REPLY_BAD_DESCRIPTOR);
    storage_manager->remove(renamed);
    home_node_service->forget(renamed, PEER);
    home_node_service->forget(renamed, backend->get_node_name());
}

TEST_F(RemoteHomeTest, MalformedRemoteRequestsAreIgnored) {
    const auto request = [](const std::string &content) {
        return RemoteRequest(content, std::string(PEER));
    };

    remote_location_query_handler(request("not a query"));
    remote_location_answer_handler(request("not an answer"));
    remote_location_forget_handler(request("/not a known home"));

    remote_unlink_handler(request("not an unlink"));
    remote_unlink_reply_handler(request("not an unlink reply"));
    remote_unlink_reply_handler(request("999999 0"));

    remote_truncate_handler(request("not a truncate"));
    remote_truncate_reply_handler(request("not a truncate reply"));
    remote_truncate_reply_handler(request("999999 0"));

    remote_rename_handler(request("not a rename"));
    remote_rename_handler(request("1 100 short"));
    remote_rename_reply_handler(request("not a rename reply"));
    remote_rename_reply_handler(request("999999 0 0"));

    remote_write_handler(request("not a write"));
    remote_close_handler(request(path + " missing"));

    EXPECT_EQ(recording.count(), 0);
    EXPECT_EQ(client.reply(std::chrono::milliseconds(50)), std::nullopt);
}
