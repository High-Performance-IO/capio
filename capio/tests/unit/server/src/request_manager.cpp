#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <future>
#include <stdexcept>
#include <string>
#include <vector>

#include "child.hpp"
#include "client-manager/request.hpp"
#include "common/requests.hpp"
#include "handlers.hpp"
#include "remote/backend/none.hpp"
#include "storage/manager.hpp"
#include "test_backend.hpp"

extern Backend *backend;
extern StorageManager *storage_manager;
extern capiocl::engine::Engine *capio_cl_engine;

TEST(ClientRequestManagerTest, EachRequestHasItsHandler) {
    for (int code = 0; code < CAPIO_NR_REQUESTS; ++code) {
        EXPECT_NE(ClientRequestManager::handlerOf(code), nullptr) << "request " << code;
    }
    EXPECT_EQ(ClientRequestManager::handlerOf(CAPIO_REQUEST_ACCESS), &access_handler);
    EXPECT_EQ(ClientRequestManager::handlerOf(CAPIO_REQUEST_SEEK), &lseek_handler);
    // Two requests, one handler: the handler reads the size of the entries from the request
    EXPECT_EQ(ClientRequestManager::handlerOf(CAPIO_REQUEST_GETDENTS), &getdents_handler);
    EXPECT_EQ(ClientRequestManager::handlerOf(CAPIO_REQUEST_GETDENTS64), &getdents_handler);
    EXPECT_EQ(ClientRequestManager::handlerOf(CAPIO_REQUEST_PATH_PART), &path_part_handler);
    EXPECT_EQ(ClientRequestManager::handlerOf(-1), nullptr);
    EXPECT_EQ(ClientRequestManager::handlerOf(CAPIO_NR_REQUESTS), nullptr);
}

TEST(ClientRequestManagerTest, ACodeThatIsNotARequestIsRefused) {
    EXPECT_FALSE(ClientRequestManager::handle(-1, ""));
    EXPECT_FALSE(ClientRequestManager::handle(CAPIO_NR_REQUESTS, ""));
}

namespace {

class ClientRequestDispatchTest : public testing::Test {
  protected:
    NoneBackend none_backend{0, nullptr};

    /// @brief The paths the storage had before the test: the others are removed after it
    std::vector<std::filesystem::path> paths_before;

    void SetUp() override {
        ASSERT_EQ(backend, nullptr);
        backend      = &none_backend;
        paths_before = storage_manager->getPaths();
    }

    void TearDown() override {
        for (const auto &path : storage_manager->getPaths()) {
            if (std::find(paths_before.begin(), paths_before.end(), path) == paths_before.end()) {
                home_node_service->forget(path, backend->get_node_name());
                storage_manager->remove(path);
            }
        }
        backend = nullptr;
    }

    static std::string request(const pid_t tid, const std::string &text) {
        return std::to_string(tid) + " " + text;
    }
};

} // namespace

TEST_F(ClientRequestDispatchTest, ARequestGoesToItsHandler) {
    TestClient client(6101);
    const std::string directory = "/request_manager_directory";

    // access of a path no server has: -1
    EXPECT_TRUE(
        ClientRequestManager::handle(CAPIO_REQUEST_ACCESS, request(client.tid, directory).c_str()));
    EXPECT_EQ(client.reply(), -1);

    EXPECT_TRUE(ClientRequestManager::handle(CAPIO_REQUEST_MKDIR,
                                             request(client.tid, "493 " + directory).c_str()));
    EXPECT_EQ(client.reply(), 0);
    EXPECT_TRUE(
        ClientRequestManager::handle(CAPIO_REQUEST_ACCESS, request(client.tid, directory).c_str()));
    EXPECT_EQ(client.reply(), 0);

    EXPECT_TRUE(
        ClientRequestManager::handle(CAPIO_REQUEST_RMDIR, request(client.tid, directory).c_str()));
    EXPECT_TRUE(client.reply().has_value());
    EXPECT_TRUE(
        ClientRequestManager::handle(CAPIO_REQUEST_ACCESS, request(client.tid, directory).c_str()));
    EXPECT_EQ(client.reply(), -1);
}

TEST_F(ClientRequestDispatchTest, MalformedRequestsWithValidatedParsersAreIgnored) {
    TestClient client(6106);
    const int codes[] = {
        CAPIO_REQUEST_ACCESS,    CAPIO_REQUEST_CREATE,   CAPIO_REQUEST_CREATE_EXCLUSIVE,
        CAPIO_REQUEST_OPEN,      CAPIO_REQUEST_TRUNCATE, CAPIO_REQUEST_CREATE_FS,
        CAPIO_REQUEST_OPEN_FS,   CAPIO_REQUEST_MKDIR,    CAPIO_REQUEST_HANDSHAKE_NAMED,
        CAPIO_REQUEST_UNLINK,    CAPIO_REQUEST_RMDIR,    CAPIO_REQUEST_RENAME,
        CAPIO_REQUEST_RENAME_FS, CAPIO_REQUEST_READ_FS,  CAPIO_REQUEST_STAT,
        CAPIO_REQUEST_SETATTR,   CAPIO_REQUEST_CONSENT};

    for (const int code : codes) {
        EXPECT_TRUE(ClientRequestManager::handle(code, "bad")) << "request " << code;
    }
    EXPECT_EQ(client.pending(), 0);
}

TEST_F(ClientRequestDispatchTest, ExclusiveCreateDistinguishesExistingAndNewFiles) {
    TestClient client(6107);
    const std::string path = "/request_manager_exclusive";
    storage_manager->addFile(path, 0);

    EXPECT_TRUE(ClientRequestManager::handle(CAPIO_REQUEST_CREATE_EXCLUSIVE,
                                             request(client.tid, "3 420 " + path).c_str()));
    EXPECT_EQ(client.reply(), 1);
    storage_manager->remove(path);

    EXPECT_TRUE(ClientRequestManager::handle(CAPIO_REQUEST_CREATE_EXCLUSIVE,
                                             request(client.tid, "3 420 " + path).c_str()));
    EXPECT_EQ(client.reply(), 0);
    EXPECT_TRUE(storage_manager->tryGet(path).has_value());
    EXPECT_EQ(storage_manager->getFileOffset(client.tid, 3), 0);
    EXPECT_TRUE(client_manager->isProducer(client.tid, path));
}

TEST_F(ClientRequestDispatchTest, ExcludedPathsFallBackToTheKernel) {
    TestClient client(6108);
    const std::string path = "/request_manager_excluded";
    capio_cl_engine->setFile(path);
    capio_cl_engine->setExclude(path, true);

    const auto expect_excluded = [&](const int code, const std::string &arguments) {
        EXPECT_TRUE(ClientRequestManager::handle(code, request(client.tid, arguments).c_str()));
        EXPECT_EQ(client.reply(), CAPIO_REPLY_EXCLUDED);
    };
    expect_excluded(CAPIO_REQUEST_ACCESS, path);
    expect_excluded(CAPIO_REQUEST_CREATE, "3 420 " + path);
    expect_excluded(CAPIO_REQUEST_CREATE_EXCLUSIVE, "3 420 " + path);
    expect_excluded(CAPIO_REQUEST_OPEN, "3 " + path);
    expect_excluded(CAPIO_REQUEST_UNLINK, path);
    expect_excluded(CAPIO_REQUEST_RMDIR, path);
    expect_excluded(CAPIO_REQUEST_SETATTR, "-1 420 0 0 " + path);

    EXPECT_TRUE(
        ClientRequestManager::handle(CAPIO_REQUEST_STAT, request(client.tid, path).c_str()));
    const auto statbuf = client.statReply();
    if (statbuf) {
        EXPECT_EQ(statbuf->st_size, CAPIO_REPLY_EXCLUDED);
    } else {
        EXPECT_TRUE(false) << "no stat reply for an excluded path";
    }

    capio_cl_engine->setExclude(path, false);
    capio_cl_engine->remove(path);
}

TEST_F(ClientRequestDispatchTest, SeekRequestsUpdateOffsetsAndReturnSparseOffsets) {
    TestClient client(6109);
    const std::string path = "/request_manager_seek";
    auto &file             = storage_manager->addFile(path, 0);
    file.insertSector(0, 100);
    file.insertSector(200, 300);
    storage_manager->addFileToTid(client.tid, 3, path, 0);

    EXPECT_TRUE(
        ClientRequestManager::handle(CAPIO_REQUEST_SEEK, request(client.tid, "3 50").c_str()));
    EXPECT_EQ(client.reply(), 50);
    EXPECT_EQ(storage_manager->getFileOffset(client.tid, 3), 50);

    EXPECT_TRUE(ClientRequestManager::handle(CAPIO_REQUEST_SEEK_DATA,
                                             request(client.tid, "3 150").c_str()));
    EXPECT_EQ(client.reply(), 200);
    EXPECT_EQ(storage_manager->getFileOffset(client.tid, 3), 200);

    EXPECT_TRUE(ClientRequestManager::handle(CAPIO_REQUEST_SEEK_HOLE,
                                             request(client.tid, "3 250").c_str()));
    EXPECT_EQ(client.reply(), 300);
    EXPECT_EQ(storage_manager->getFileOffset(client.tid, 3), 300);

    EXPECT_TRUE(ClientRequestManager::handle(CAPIO_REQUEST_SEEK_DATA,
                                             request(client.tid, "3 300").c_str()));
    EXPECT_EQ(client.reply(), -1);
    EXPECT_EQ(storage_manager->getFileOffset(client.tid, 3), 300);
    EXPECT_TRUE(ClientRequestManager::handle(CAPIO_REQUEST_SEEK_HOLE,
                                             request(client.tid, "3 300").c_str()));
    EXPECT_EQ(client.reply(), -1);
    EXPECT_EQ(storage_manager->getFileOffset(client.tid, 3), 300);

    home_node_service->learn(path, backend->get_node_name());
    EXPECT_TRUE(
        ClientRequestManager::handle(CAPIO_REQUEST_SEEK_END, request(client.tid, "3").c_str()));
    const auto statbuf = client.statReply();
    if (statbuf) {
        EXPECT_EQ(statbuf->st_size, 300);
    } else {
        EXPECT_TRUE(false) << "no stat reply for SEEK_END";
    }
}

TEST_F(ClientRequestDispatchTest, TruncateRequestEmptiesFile) {
    TestClient client(6105);
    const std::string path = "/request_manager_truncate";
    auto &file             = storage_manager->addFile(path, 16);
    file.createBuffer(path, false);
    file.read("abcdef", 0);
    storage_manager->addFileToTid(client.tid, 3, path, 0);

    constexpr int TRUNCATE_REQUEST = 31; // CAPIO_REQUEST_TRUNCATE
    EXPECT_TRUE(ClientRequestManager::handle(TRUNCATE_REQUEST, request(client.tid, "3").c_str()));
    EXPECT_EQ(client.reply(), 0);
    EXPECT_EQ(file.getFileSize(), 0);
    storage_manager->remove(path);
}

TEST_F(ClientRequestDispatchTest, RmdirOfAMissingDirectoryAnswersTwo) {
    TestClient client(6103);
    const std::string directory = "/request_manager_missing_directory";

    EXPECT_TRUE(
        ClientRequestManager::handle(CAPIO_REQUEST_RMDIR, request(client.tid, directory).c_str()));
    EXPECT_EQ(client.reply(), 2);
}

TEST_F(ClientRequestDispatchTest, TheBeginningOfALongPathComesInPathParts) {
    TestClient client(6102);
    // The path of the access is "/request_manager_" + "long_path": the part arrives first
    EXPECT_TRUE(ClientRequestManager::handle(CAPIO_REQUEST_PATH_PART,
                                             request(client.tid, "/request_manager_").c_str()));
    EXPECT_EQ(client.pending(), 0); // no reply to a part
    EXPECT_TRUE(ClientRequestManager::handle(CAPIO_REQUEST_MKDIR,
                                             request(client.tid, "493 long_path").c_str()));
    EXPECT_EQ(client.reply(), 0);
    EXPECT_TRUE(storage_manager->tryGet("/request_manager_long_path"));
}

namespace {

/// @brief Stop the requests, and check that one sent afterwards is not handled. It never ends, so
/// the child that runs this exits without returning.
[[noreturn]] void stop_and_send_a_request() {
    TestClient client(6103);
    EXPECT_TRUE(ClientRequestManager::stop(std::chrono::milliseconds(100)));
    auto handled = std::async(std::launch::async, [&client] {
        return ClientRequestManager::handle(
            CAPIO_REQUEST_ACCESS,
            (std::to_string(client.tid) + " /request_manager_stopped").c_str());
    });
    EXPECT_EQ(handled.wait_for(std::chrono::milliseconds(200)), std::future_status::timeout);
    EXPECT_EQ(client.pending(), 0);
    std::fflush(nullptr);
#ifdef CAPIO_COVERAGE
    __gcov_dump(); // _exit does not write it
#endif
    _exit(testing::Test::HasFailure() ? 1 : 0);
}

} // namespace

TEST_F(ClientRequestDispatchTest, AfterStopNoRequestIsHandled) {
    // stop() holds the requests for good, as the teardown of the server does: in a child
    EXPECT_EQ(run_in_child(stop_and_send_a_request), 0);
}
