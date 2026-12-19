#ifndef CAPIO_SERVER_DIRECTORY_TEST_HPP
#define CAPIO_SERVER_DIRECTORY_TEST_HPP
#include <gtest/gtest.h>

#include <string>

#include "capiocl.hpp"
#include "capiocl/engine.h"
#include "client-manager/client_manager.hpp"
#include "common/requests.hpp"
#include "remote/backend/none.hpp"
#include "remote/handlers/directory.hpp"
#include "remote/home_node_service.hpp"
#include "storage/manager.hpp"
#include "test_backend.hpp"
#include "utils/capiocl_adapter.hpp"

extern StorageManager *storage_manager;
extern ClientManager *client_manager;
extern Backend *backend;
extern HomeNodeService *home_node_service;

/*
 * A directory made through one server, its home, and a file created in it through another. The
 * other server must not abort ("not found in local storage") nor keep a listing of its own: it
 * keeps a stand-in that points to the home, and the entry goes to the home's listing.
 */
class RemoteDirectoryTest : public testing::Test {
  protected:
    static constexpr pid_t TID   = 6161;
    const std::string other_node = "another-node";
    std::filesystem::path dir;

    void SetUp() override {
        ASSERT_EQ(backend, nullptr);
        backend        = &test_backend;
        static int run = 0;
        dir            = std::string("remote_directory_") +
                         testing::UnitTest::GetInstance()->current_test_info()->name() + "_" +
                         std::to_string(run++);
        client_manager->registerClient(TID, "writer");
    }

    void TearDown() override {
        if (storage_manager->tryGet(dir)) { // the stat test makes no entry for the directory
            storage_manager->remove(dir);
        }
        client_manager->removeClient(TID);
        backend = nullptr;
    }

  private:
    NoneBackend test_backend{0, nullptr};
};

TEST_F(RemoteDirectoryTest, fileInADirectoryOfAnotherServerLeavesAStandInPointingToItsHome) {
    home_node_service->learn(dir, other_node);

    storage_manager->updateDirectory(TID, dir / "file");

    const auto stand_in = storage_manager->tryGet(dir);
    ASSERT_TRUE(stand_in) << "no stand-in for the directory of another server";
    EXPECT_EQ(stand_in->get().getCurrentDirectoryFileCount(), 0u)
        << "the entry was added here, not at the directory's home";
    EXPECT_EQ(home_node_service->getHome(dir), other_node) << "the stand-in took over the home";

    // A second file in the same directory goes to the home as well.
    storage_manager->updateDirectory(TID, dir / "second");
    EXPECT_EQ(stand_in->get().getCurrentDirectoryFileCount(), 0u);
}

TEST_F(RemoteDirectoryTest, homeAddsAndRemovesTheEntriesOfAnotherServer) {
    storage_manager->addDirectory(dir);
    home_node_service->learn(dir, backend->get_node_name());

    const std::string file = (dir / "file").native();
    remote_directory_entry_add_handler(RemoteRequest(
        std::to_string(CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_ADD).insert(0, 2, '0') + " " + file,
        other_node));
    EXPECT_EQ(storage_manager->get(dir).getCurrentDirectoryFileCount(), 1u);

    remote_directory_entry_remove_handler(RemoteRequest(
        std::to_string(CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_REMOVE).insert(0, 2, '0') + " " + file,
        other_node));
    EXPECT_EQ(storage_manager->get(dir).getCurrentDirectoryFileCount(), 0u);
}

namespace {
const std::string NODE_A = "node-a";
const std::string NODE_B = "node-b";

/// @brief This server and two others, whose requests the tests write by hand
class PeersBackend : public RecordingBackend {
  public:
    const std::set<std::string> get_nodes() override { return {node_name, NODE_A, NODE_B}; }

    /// @brief The request with @p code about @p path, as the servers send it
    static std::string request(const int code, const std::string &path) {
        char header[8];
        snprintf(header, sizeof(header), "%04d ", code);
        return header + path;
    }
};
} // namespace

/*
 * The root is held by every server, none is its home: a file created in it goes to the listing of
 * each of them, or `ls` of the root on another server would not show it.
 */
class RootDirectoryTest : public testing::Test {
  protected:
    static constexpr pid_t TID = 6162;
    PeersBackend recording;
    ScopedTestBackend scoped{&recording};
    bool had_root = false;
    std::string file;

    void SetUp() override {
        static int run = 0;
        file           = "/root_entry_" + std::to_string(run++);
        had_root       = storage_manager->tryGet("/").has_value();
        client_manager->registerClient(TID, "writer");
        if (!had_root) {
            storage_manager->createDirectory(TID, "/");
        }
    }

    void TearDown() override {
        storage_manager->removeLocalDirectoryEntry(file);
        if (!had_root && storage_manager->tryGet("/")) {
            storage_manager->remove("/"); // later tests expect the storage as it was
        }
        for (const auto &node : {backend->get_node_name(), NODE_A, NODE_B}) {
            home_node_service->forget("/", node);
        }
        client_manager->removeClient(TID);
    }

    /// @brief The targets of the requests sent so far, with the request they were sent
    std::multimap<std::string, std::string> sent() {
        std::multimap<std::string, std::string> result;
        for (size_t i = 0; i < recording.count(); i++) {
            const auto message = recording.message(i);
            result.emplace(message->second, message->first);
        }
        return result;
    }

    size_t listed() const { return storage_manager->get("/").getCurrentDirectoryFileCount(); }
};

TEST_F(RootDirectoryTest, aFileInTheRootIsAddedToTheListingOfEveryOtherServer) {
    const size_t before = listed();

    storage_manager->updateDirectory(TID, file);

    EXPECT_EQ(listed(), before + 1);
    const auto requests = sent();
    ASSERT_EQ(requests.size(), 2u);
    const auto add = PeersBackend::request(CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_ADD, file);
    EXPECT_EQ(requests.count(NODE_A), 1u);
    EXPECT_EQ(requests.find(NODE_A)->second, add);
    EXPECT_EQ(requests.count(NODE_B), 1u);
    EXPECT_EQ(requests.find(NODE_B)->second, add);
    EXPECT_EQ(home_node_service->getHome("/"), backend->get_node_name())
        << "the root became a stand-in of another server";
}

TEST_F(RootDirectoryTest, aRemovedFileLeavesTheListingOfEveryOtherServer) {
    storage_manager->updateDirectory(TID, file);
    const size_t listed_with_file = listed();
    const size_t sent_before      = recording.count();

    storage_manager->removeFromDirectory(file);

    EXPECT_EQ(listed(), listed_with_file - 1);
    ASSERT_EQ(recording.count(), sent_before + 2);
    const auto remove = PeersBackend::request(CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_REMOVE, file);
    EXPECT_EQ(recording.message(sent_before)->first, remove);
    EXPECT_EQ(recording.message(sent_before + 1)->first, remove);
}

TEST_F(RootDirectoryTest, anEntryThatAnotherServerSendsIsNotSentOnToTheOthers) {
    const size_t before = listed();

    remote_directory_entry_add_handler(RemoteRequest(
        PeersBackend::request(CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_ADD, file), NODE_A));
    EXPECT_EQ(listed(), before + 1);
    // The sender told every server: sending it on would make the servers repeat it forever
    EXPECT_EQ(recording.count(), 0u);

    remote_directory_entry_remove_handler(RemoteRequest(
        PeersBackend::request(CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_REMOVE, file), NODE_A));
    EXPECT_EQ(listed(), before);
    EXPECT_EQ(recording.count(), 0u);
}

TEST_F(RootDirectoryTest, aDirectoryThisServerHoldsIsNotSentToTheOthers) {
    const std::string dir = "/root_test_local_dir_" + std::to_string(::getpid());
    storage_manager->createDirectory(TID, dir);
    const size_t after_creation = recording.count();

    storage_manager->updateDirectory(TID, dir + "/inner");

    EXPECT_EQ(recording.count(), after_creation) << "an entry of a local directory was sent";

    storage_manager->removeLocalDirectoryEntry(dir + "/inner");
    storage_manager->removeLocalDirectoryEntry(dir);
    storage_manager->remove(dir);
    home_node_service->forget(dir, backend->get_node_name());
}

/*
 * A directory whose home is another server: what this server sends it, and what it ignores.
 */
class DirectoryOfAnotherServerTest : public testing::Test {
  protected:
    static constexpr pid_t TID = 6163;
    PeersBackend recording;
    ScopedTestBackend scoped{&recording};
    std::string dir;

    void SetUp() override {
        static int run = 0;
        dir            = "/another_server_dir_" + std::to_string(run++);
        client_manager->registerClient(TID, "writer");
    }

    void TearDown() override {
        if (storage_manager->tryGet(dir)) {
            storage_manager->remove(dir);
        }
        home_node_service->forget(dir, NODE_A);
        client_manager->removeClient(TID);
    }
};

TEST_F(DirectoryOfAnotherServerTest, aRemovedFileIsRemovedFromTheListingOfTheHome) {
    home_node_service->learn(dir, NODE_A);
    storage_manager->updateDirectory(TID, dir + "/file"); // leaves the stand-in
    const size_t sent_before = recording.count();

    storage_manager->removeFromDirectory(dir + "/file");

    ASSERT_EQ(recording.count(), sent_before + 1);
    const auto message = recording.message(sent_before);
    EXPECT_EQ(message->second, NODE_A);
    EXPECT_EQ(message->first,
              PeersBackend::request(CAPIO_SERVER_REQUEST_DIRECTORY_ENTRY_REMOVE, dir + "/file"));
    EXPECT_EQ(storage_manager->get(dir).getCurrentDirectoryFileCount(), 0u);
}

TEST_F(DirectoryOfAnotherServerTest, anEntryForADirectoryThisServerDoesNotHoldIsIgnored) {
    EXPECT_NO_THROW(storage_manager->addRemoteDirectoryEntry(dir + "/file"));

    EXPECT_FALSE(storage_manager->tryGet(dir)) << "the entry made a directory";
    EXPECT_EQ(recording.count(), 0u);
}

TEST_F(DirectoryOfAnotherServerTest,
       anEntryRemovedFromADirectoryThisServerDoesNotHoldChangesNothing) {
    EXPECT_NO_THROW(storage_manager->removeLocalDirectoryEntry(dir + "/file"));

    EXPECT_FALSE(storage_manager->tryGet(dir));
    EXPECT_EQ(recording.count(), 0u);
}

#endif // CAPIO_SERVER_DIRECTORY_TEST_HPP
