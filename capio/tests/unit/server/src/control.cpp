#include <gtest/gtest.h>

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include <jsoncons/json.hpp>

#include "child.hpp"
#include "client-manager/client_manager.hpp"
#include "common/control.hpp"
#include "common/requests.hpp"
#include "control/control_dispatcher.hpp"
#include "control/control_relay.hpp"
#include "control/control_serializer.hpp"
#include "control/control_service.hpp"
#include "handlers.hpp"
#include "remote/handlers/control.hpp"
#include "remote/home_node_service.hpp"
#include "storage/fs_storage_manager.hpp"
#include "storage/manager.hpp"
#include "test_backend.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/fs_root.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"
#include "utils/thread_manager.hpp"

extern capiocl::engine::Engine *capio_cl_engine;

namespace {

using jsoncons::json;
using namespace std::chrono_literals;

/// @brief Make a dispatcher with the managers of the unit-test server
/// @param started time used for the uptime of INFO
/// @param timeout relay timeout, or the configured timeout when empty
/// @return the dispatcher with explicit dependencies
std::unique_ptr<ControlDispatcher> makeDispatcher(
    const std::chrono::steady_clock::time_point started    = std::chrono::steady_clock::now(),
    const std::optional<std::chrono::milliseconds> timeout = std::nullopt) {
    return std::make_unique<ControlDispatcher>(
        *backend, *client_manager, *storage_manager, *home_node_service, thread_manager(),
        RuntimeConfiguration::get(), *capio_cl_engine, fs_root(),
        timeout.value_or(RuntimeConfiguration::get().getControlRelayTimeout()), started);
}

/// @brief Attach a dispatcher to @p service
/// @param service service that will serve the requests
void attachDispatcher(ControlService &service) {
    service.setDispatcher(makeDispatcher(service.startTime()));
}

/// @brief The reads and writes of frames of the service, for the side of a monitor
struct Frames : ControlService {
    using ControlService::readFrame;
    using ControlService::writeFrame;
};

/// @brief Send @p request on @p fd and read its reply, null if the connection closed
json ask(const int fd, const std::string &request) {
    std::string reply;
    if (!Frames::writeFrame(fd, request) ||
        !Frames::readFrame(fd, reply, CAPIO_CONTROL_MAX_FRAME_SIZE)) {
        return json::null();
    }
    return json::parse(reply);
}

/// @brief Whether the service closed the connection @p fd, without a reply
bool is_closed(const int fd) {
    const timeval timeout{5, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    char byte = 0;
    return recv(fd, &byte, 1, 0) == 0;
}

/// @brief The configuration of the server with @p overrides, back to the default at the end
class ScopedConfiguration {
  public:
    explicit ScopedConfiguration(const std::vector<std::string> &overrides) {
        RuntimeConfiguration::set(RuntimeConfiguration(std::nullopt, overrides));
    }
    ~ScopedConfiguration() { RuntimeConfiguration::set(RuntimeConfiguration()); }
    ScopedConfiguration(const ScopedConfiguration &)            = delete;
    ScopedConfiguration &operator=(const ScopedConfiguration &) = delete;
};

/// @brief A backend with a network of its own, as the one of the tailnet: a listener on the host
class NetworkBackend : public RecordingBackend {
  public:
    std::string network     = R"({"Self":{"HostName":"me"}})"; ///< what status() returns
    unsigned int port       = 0;                               ///< where the service listens
    unsigned int asked_port = 0;                               ///< where it was asked to

    std::function<void()> on_receive; ///< called while a file is received

    void recv_file(char *data, const long int nbytes, const std::string &source) override {
        if (on_receive) {
            on_receive();
        }
        RecordingBackend::recv_file(data, nbytes, source);
    }
    std::string status() override { return network; }
    [[nodiscard]] bool hasNetwork() const override { return true; }
    int listenService(const unsigned int asked) override {
        asked_port         = asked;
        const int listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_in address{};
        address.sin_family      = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size          = sizeof(address);
        EXPECT_EQ(bind(listener, reinterpret_cast<sockaddr *>(&address), size), 0);
        EXPECT_EQ(listen(listener, 8), 0);
        getsockname(listener, reinterpret_cast<sockaddr *>(&address), &size);
        port = ntohs(address.sin_port);
        return listener;
    }
    int acceptService(const int listener) override { return accept(listener, nullptr, nullptr); }

    [[nodiscard]] int dial() const {
        const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_in address{};
        address.sin_family      = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port        = htons(static_cast<std::uint16_t>(port));
        EXPECT_EQ(connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)), 0);
        return fd;
    }
};

/// @brief A backend that monitors connect to, as the one of MTCL
struct MonitoredBackend : RecordingBackend {
    [[nodiscard]] bool acceptsMonitors() const override { return true; }
};

} // namespace

TEST(ControlSerializerTest, FormatsSnapshotsWithoutServerState) {
    ControlSerializer serializer("node-a");
    ControlSerializer::Client client;
    client.tid      = 42;
    client.pid      = 40;
    client.app      = "app\xE9";
    client.variant  = CAPIO_VARIANT_FS;
    client.produced = {"/a", "/b"};

    const auto clients = json::parse(serializer.clients({client}));
    ASSERT_EQ(clients["node"].as<std::string>(), "node-a");
    ASSERT_EQ(clients["data"].size(), 1U);
    EXPECT_EQ(clients["data"][0]["app"].as<std::string>(), "app?");
    EXPECT_EQ(clients["data"][0]["variant"].as<std::string>(), "fs");
    EXPECT_EQ(clients["data"][0]["produced"].size(), 2U);

    ControlSerializer::Waiter waiter;
    waiter.id          = 7;
    waiter.waiter      = true;
    waiter.name        = "open";
    waiter.client      = 42;
    waiter.releasable  = true;
    const auto waiters = json::parse(serializer.waiters({waiter}));
    EXPECT_EQ(waiters["data"][0]["id"].as<std::string>(), "7");
    EXPECT_EQ(waiters["data"][0]["kind"].as<std::string>(), "waiter");
    EXPECT_TRUE(waiters["data"][0]["app"].is_null());
}

class ControlDispatcherTest : public testing::Test {
  protected:
    NetworkBackend network;
    ScopedTestBackend scoped{&network};
    std::unique_ptr<ControlDispatcher> dispatcher;
    ControlRelay &relay;

    ControlDispatcherTest()
        : dispatcher(makeDispatcher(std::chrono::steady_clock::now(), 300ms)),
          relay(dispatcher->relay()) {}

    json run(const std::string &request) const { return json::parse(dispatcher->execute(request)); }

    /// @brief The other servers answer @p replies, one after the other, to what is sent from now on
    std::thread others(const std::vector<std::string> &replies) {
        return std::thread([this, replies, index = network.count()]() mutable {
            for (const auto &reply : replies) {
                const auto message = network.message(index++);
                ASSERT_TRUE(message.has_value());
                EXPECT_TRUE(relay.answer(std::stol(request_number(message->first)), reply));
            }
        });
    }
    const std::string pong = R"({"ok":true,"node":"other","data":{"pong":true}})";
};

TEST_F(ControlDispatcherTest, AnInvalidRequestIsAnError) {
    for (const std::string request :
         {"", " ", "99 .", "x .", "-1 .", "1x .", "13 .", "-3 .", "3x ."}) {
        const auto reply = run(request);
        EXPECT_FALSE(reply["ok"].as<bool>()) << request;
        EXPECT_EQ(reply["error"].as<std::string>(), "invalid request code") << request;
    }
}

TEST_F(ControlDispatcherTest, ARequestForThisServerIsNotRelayed) {
    EXPECT_TRUE(run("1 " + std::string(backend->get_node_name().c_str()))["ok"].as<bool>());
    EXPECT_TRUE(run("1")["ok"].as<bool>()); // the target defaults to here
    EXPECT_EQ(network.count(), 0U);
}

TEST_F(ControlDispatcherTest, ARequestForAnotherServerIsRelayed) {
    const std::string reply = R"({"ok":true,"node":"other","data":1})";
    auto other              = others({reply});
    EXPECT_EQ(dispatcher->execute("4 other /a  b c"), reply); // as it is
    other.join();
    const auto message = network.message(0);
    EXPECT_EQ(message->second, "other");
    EXPECT_EQ(message->first, "0020 1 0 4 . /a  b c");
}

TEST_F(ControlDispatcherTest, AServerThatCannotAnswerIsAnError) {
    const auto why = [this](const std::string &request) {
        return run(request)["error"].as<std::string>();
    };
    EXPECT_EQ(why("1 silent"), "'silent' did not answer in 300 ms");
    EXPECT_FALSE(relay.answer(1, pong)); // too late
    network.lost_server = "gone";
    EXPECT_EQ(why("1 gone"), "this server is not connected to 'gone'");
    EXPECT_EQ(why("4 other /" + std::string(CAPIO_SERVER_REQUEST_MAX_SIZE, 'a')),
              "the request is too long for another server");
    EXPECT_EQ(network.count(), 1U);
}

TEST_F(ControlDispatcherTest, StoppingEndsTheRequestsThatWait) {
    ControlRelay slow{*backend, 1min};
    std::thread stopper([&] {
        EXPECT_TRUE(network.message(0).has_value());
        slow.stop();
    });
    EXPECT_THROW(slow.ask("other", "1 ."), std::runtime_error);
    stopper.join();
    EXPECT_THROW(slow.ask("other", "1 ."), std::runtime_error); // and the ones that come later
}

TEST_F(ControlDispatcherTest, PingTimesTheRequestsToAnotherServer) {
    EXPECT_TRUE(run("6 .")["data"]["pong"].as<bool>());
    auto other      = others({pong, pong});
    const auto ping = run("6 . other 2")["data"];
    other.join();
    EXPECT_EQ(ping["to"].as<std::string>(), "other");
    EXPECT_EQ(ping["rounds"].as<int>(), 2);
    EXPECT_GT(ping["rtt_us_min"].as<double>(), 0);
    EXPECT_GE(ping["rtt_us_max"].as<double>(), ping["rtt_us_median"].as<double>());
    EXPECT_FALSE(run("6 . other x")["ok"].as<bool>());

    other = others({R"({"ok":false,"node":"other","error":"it is off"})"});
    EXPECT_EQ(run("6 . other")["error"].as<std::string>(), "other: it is off");
    other.join();
}

TEST_F(ControlDispatcherTest, ProbeTimesBytesToAnotherServer) {
    auto other       = others({pong, pong, pong, R"({"ok":true,"data":{"received":1000}})"});
    const auto probe = run("7 . other 1000")["data"];
    other.join();
    EXPECT_EQ(probe["bytes"].as<int>(), 1000);
    EXPECT_GT(probe["mbit_s"].as<double>(), 0);
    EXPECT_EQ(network.file(0).size(), 1000U);
    EXPECT_EQ(network.message(3)->first, "0020 4 1000 7 .");

    other = others({pong, pong, pong, R"({"ok":true,"data":{"received":1}})"});
    EXPECT_FALSE(run("7 . other 1000")["ok"].as<bool>());
    other.join();
    const std::string here = backend->get_node_name().c_str();
    EXPECT_FALSE(run("7 . " + here)["ok"].as<bool>());
    EXPECT_EQ(json::parse(dispatcher->execute("7 .", 5))["data"]["received"].as<int>(), 5);
}

TEST_F(ControlDispatcherTest, HelloAndInfoTellWhatTheServerIs) {
    EXPECT_EQ(run("0 .")["data"]["protocol"].as<int>(), CAPIO_CONTROL_PROTOCOL_VERSION);
    const auto info = run("1 .");
    EXPECT_EQ(info["node"].as<std::string>(), backend->get_node_name().c_str());
    EXPECT_EQ(info["data"]["version"].as<std::string>(), CAPIO_VERSION);
    EXPECT_EQ(info["data"]["pid"].as<int>(), getpid());
    EXPECT_EQ(info["data"]["backend"].as<std::string>(), "none");
    EXPECT_GE(info["data"]["uptime_s"].as<double>(), 0);
}

TEST_F(ControlDispatcherTest, PeersListTheNodesAndTheStatusOfTheNetwork) {
    auto peers = run("2 .")["data"];
    ASSERT_EQ(peers["nodes"].size(), 1U);
    EXPECT_EQ(peers["nodes"][0].as<std::string>(), backend->get_node_name().c_str());
    EXPECT_EQ(peers["status"]["Self"]["HostName"].as<std::string>(), "me");

    network.network = "not JSON";
    peers           = run("2 .")["data"];
    EXPECT_TRUE(peers["status"].is_null());
    EXPECT_TRUE(peers.contains("status_error"));

    network.network = ""; // a backend without a network of its own
    peers           = run("2 .")["data"];
    EXPECT_TRUE(peers["status"].is_null());
    EXPECT_FALSE(peers.contains("status_error"));
}

TEST_F(ControlDispatcherTest, ClientsListTheirAppAndTheirFiles) {
    // the clients that other tests leave are listed too
    const auto client = [this](const int tid) {
        const auto clients = run("3 .")["data"];
        const auto found =
            std::find_if(clients.array_range().begin(), clients.array_range().end(),
                         [tid](const json &one) { return one["tid"].as<int>() == tid; });
        return found == clients.array_range().end() ? json::null() : *found;
    };
    const auto others = run("1 .")["data"]["clients"].as<size_t>();
    client_manager->registerClient(6162, "py", false, 6160, CAPIO_VARIANT_FS);
    const TestClient other(6161);
    client_manager->registerProducedFile(6162, "/control/b");
    client_manager->registerProducedFile(6162, "/control/a");

    EXPECT_EQ(run("1 .")["data"]["clients"].as<size_t>(), others + 2);
    EXPECT_EQ(run("3 .")["data"].size(), others + 2);
    EXPECT_EQ(client(6161), json::parse(R"({"tid":6161,"pid":6161,"app":"test-client","variant":"",
                                          "produced":[]})"));
    EXPECT_EQ(client(6162), json::parse(R"({"tid":6162,"pid":6160,"app":"py","variant":"fs",
                                          "produced":["/control/a","/control/b"]})"));
    client_manager->removeClient(6162);
    EXPECT_TRUE(client(6162).is_null());
    EXPECT_EQ(run("10 .")["data"].size(), 0U); // the service is off: there is no history
}

TEST_F(ControlDispatcherTest, ANameThatIsNotUtf8DoesNotBreakTheReply) {
    client_manager->registerClient(6163, "app\xE9");
    for (const std::string file : {"/\xC3\xA8 \"q\"", "/\xFF\xFE", "/\xE8"}) {
        client_manager->registerProducedFile(6163, file);
    }
    const auto text = dispatcher->execute("3 .");
    client_manager->removeClient(6163);
    EXPECT_NE(text.find("\"app\":\"app?\""), std::string::npos) << text;
    EXPECT_NE(text.find(R"(["/è \"q\"","/?","/??"])"), std::string::npos) << text;
}

/// @brief A file that this server holds, for the scope
class ScopedFile {
    const std::string _path;

  public:
    CapioFile &file;

    explicit ScopedFile(const std::string &path)
        : _path(path), file(storage_manager->addFile(path, 0)) {
        file.createBuffer(path, true);
    }
    ~ScopedFile() { storage_manager->remove(_path); }
    ScopedFile(const ScopedFile &)            = delete;
    ScopedFile &operator=(const ScopedFile &) = delete;
};

TEST_F(ControlDispatcherTest, FilesTellWhatIsHeldOfThem) {
    const ScopedFile a("/some files/a"), b("/some files/b"), other("/other");
    a.file.read(std::string_view("abcd"), 0);
    a.file.read(std::string_view("xy"), 10); // [4, 10) is a hole
    a.file.addFd(6171, 5);
    b.file.setCommitted();

    const auto files       = run("4 . /some files")["data"];
    const std::string here = backend->get_node_name().c_str();
    ASSERT_EQ(files["memory"].size(), 2U);
    EXPECT_EQ(files["memory"][0],
              json::parse(R"({"path":"/some files/a","directory":false,"committed":false,"size":12,
                              "stored":6,"open":[{"tid":6171,"fd":5}],"home":")" +
                          here + "\"}"));
    EXPECT_TRUE(files["memory"][1]["committed"].as<bool>());
    EXPECT_FALSE(files["truncated"].as<bool>());
    EXPECT_GE(run("4 .")["data"]["memory"].size(), 3U);
    a.file.removeFd(6171, 5);
}

TEST_F(ControlDispatcherTest, AListThatIsTooLongIsCutByPath) {
    const ScopedFile c("/cut/c"), a("/cut/a"), b("/cut/b");
    const auto [all, more] = storage_manager->files("/cut/", 3);
    EXPECT_EQ(all.size(), 3U);
    EXPECT_FALSE(more);
    const auto [first, cut] = storage_manager->files("/cut/", 2);
    ASSERT_EQ(first.size(), 2U);
    EXPECT_EQ(first[0].path, "/cut/a");
    EXPECT_EQ(first[1].path, "/cut/b");
    EXPECT_TRUE(cut);
}

TEST_F(ControlDispatcherTest, ReadReturnsTheBytesThatAreHere) {
    const ScopedFile some("/some bytes");
    EXPECT_EQ(run("12 . 0 16 /some bytes")["data"]["pieces"].size(), 0U);
    some.file.read(std::string_view("ab\n\xff"), 0);
    some.file.read(std::string_view("yz"), 10); // [4, 10) is a hole
    EXPECT_EQ(run("12 . 0 16 /some bytes")["data"],
              json::parse(R"({"path":"/some bytes","held":"memory","size":12,"offset":0,"count":16,
                              "pieces":[{"offset":0,"hex":"61620aff"},{"offset":10,"hex":"797a"}]})"));
    EXPECT_EQ(run("12 . 1 2 /some bytes")["data"]["pieces"],
              json::parse(R"([{"offset":1,"hex":"620a"}])"));
    EXPECT_EQ(run("12 . 99 2 /some bytes")["data"]["pieces"].size(), 0U);
    EXPECT_EQ(run("12 . 0 999999999 /some bytes")["data"]["count"].as<long>(),
              CAPIO_CONTROL_MAX_READ_SIZE);
}

TEST_F(ControlDispatcherTest, ReadRefusesWhatIsNotAFileHere) {
    for (const std::string args : {"", "0", "0 16", "-1 16 /a", "0 0 /a", "0 16 relative", "x 1 /a",
                                   "9223372036854775807 1 /a"}) {
        EXPECT_EQ(run("12 . " + args)["error"].as<std::string>().rfind("expected", 0), 0U) << args;
    }
    EXPECT_EQ(run("12 . 0 16 /missing")["error"].as<std::string>(),
              "this server does not have /missing");
    storage_manager->addDirectory("/a directory");
    EXPECT_EQ(run("12 . 0 16 /a directory")["error"].as<std::string>(),
              "/a directory is a directory");
    storage_manager->remove("/a directory");
}

/// @brief A read and a list do not wait for a transfer to the file, which may take long
TEST_F(ControlDispatcherTest, AFileThatIsReceivingDataIsNotWaitedFor) {
    const ScopedFile slow("/slow");
    slow.file.read(std::string_view("ab"), 0);
    std::promise<void> begun, end;
    network.incoming_file = "cd";
    network.on_receive    = [&] {
        begun.set_value();
        end.get_future().wait();
    };
    std::thread transfer([&] { slow.file.read(std::string("other"), 2, 2); });
    begun.get_future().wait();
    auto answers      = std::async(std::launch::async, [this] {
        return std::make_pair(run("4 . /slow"), run("12 . 0 9 /slow"));
    });
    const bool waited = answers.wait_for(5s) != std::future_status::ready;
    end.set_value();
    transfer.join();
    EXPECT_FALSE(waited);
    const auto [files, bytes] = answers.get();
    EXPECT_EQ(files["data"]["memory"].size(), 1U);
    EXPECT_EQ(bytes["data"]["pieces"][0]["hex"].as<std::string>(), "6162");
    EXPECT_EQ(run("12 . 0 9 /slow")["data"]["pieces"][0]["hex"].as<std::string>(), "61626364");
}

TEST_F(ControlDispatcherTest, CommitWakesTheClientsThatWait) {
    const ScopedFile open("/never closed");
    auto waiter = std::async(std::launch::async, [&open] { open.file.waitForCommit(); });
    EXPECT_EQ(waiter.wait_for(50ms), std::future_status::timeout);
    EXPECT_TRUE(run("8 . /never closed")["ok"].as<bool>());
    EXPECT_EQ(waiter.wait_for(5s), std::future_status::ready);
    EXPECT_TRUE(open.file.isCommitted());
    EXPECT_EQ(run("8 . /missing")["error"].as<std::string>(), "this server does not have /missing");
    EXPECT_FALSE(run("8 .")["ok"].as<bool>());
}

/// @brief The waiter of @p client, null if none
json waiter_of(const json &waiters, const int client) {
    for (const auto &waiter : waiters["data"].array_range()) {
        if (waiter["client"].as<int>() == client) {
            return waiter;
        }
    }
    return json::null();
}

TEST_F(ControlDispatcherTest, AnOpenThatWaitsIsReleasedAsAMissingFile) {
    TestClient client(6181);
    handle_open(client.tid, 5, "/nobody creates it");
    const auto waiter = waiter_of(run("5 ."), client.tid);
    EXPECT_EQ(waiter["kind"].as<std::string>(), "waiter");
    EXPECT_EQ(waiter["name"].as<std::string>(), "open of /nobody creates it by 6181: its creation");
    EXPECT_EQ(waiter["app"].as<std::string>(), "test-client");
    EXPECT_GE(waiter["seconds"].as<double>(), 0);
    EXPECT_TRUE(waiter["releasable"].as<bool>());
    EXPECT_GE(run("1 .")["data"]["threads"].as<int>(), 1);
    EXPECT_EQ(client.reply(50ms), std::nullopt);

    const auto id = waiter["id"].as<std::string>();
    EXPECT_EQ(run("9 . " + id)["data"]["released"].as<std::string>(), id);
    EXPECT_EQ(client.reply(), 1); // ENOENT
    EXPECT_EQ(run("9 . " + id)["error"].as<std::string>(), "it was released already");
    EXPECT_TRUE(waiter_of(run("5 ."), client.tid)["released"].as<bool>());

    // The file comes later: the client has no such descriptor, and gets no other answer
    home_node_service->setHome("/nobody creates it");
    EXPECT_EQ(client.reply(100ms), std::nullopt);
    EXPECT_TRUE(waiter_of(run("5 ."), client.tid).is_null());
    EXPECT_TRUE(storage_manager->getFileDescriptors(client.tid).empty());
}

TEST_F(ControlDispatcherTest, AReadThatWaitsIsReleasedAsTheEndOfTheFile) {
    const std::string path = "/never complete";
    TestClient client(6182);
    {
        const ScopedFile open(path);
        storage_manager->addFileToTid(client.tid, 5, path, 0);
        storage_manager->setFileOffset(client.tid, 5, 3);
        handle_local_read(client.tid, 5, 10, false);
        const auto id = waiter_of(run("5 ."), client.tid)["id"].as<std::string>();
        EXPECT_TRUE(run("9 . " + id)["ok"].as<bool>());
        EXPECT_EQ(client.reply(), 3); // where it was: 0 bytes

        open.file.read(std::string_view("0123456789abcdef"), 0);
        open.file.setCommitted();
        EXPECT_EQ(client.reply(100ms), std::nullopt);
        EXPECT_EQ(storage_manager->getFileOffset(client.tid, 5), 3); // the next read starts there
        storage_manager->removeFromTid(client.tid, 5);
    }
}

/*
 * In a child: the root of the server is set once.
 */
TEST(ControlDiskTest, TheWaitsOfTheFsVariantAreReleased) {
    EXPECT_EQ(run_in_child([] {
                  namespace fs = std::filesystem;
                  const fs::path root =
                      fs::temp_directory_path() / ("capio-release-" + std::to_string(getpid()));
                  fs::create_directories(root);
                  std::ofstream(root / "partial") << "abc";
                  ASSERT_TRUE(fs_root().set(root));
                  capio_cl_engine->startFileSystemMonitor(root, root);
                  capio_cl_engine->setCommitRule("/partial", capiocl::commitRules::ON_CLOSE);
                  FsStorageManager files;
                  fs_storage_manager = &files;
                  RecordingBackend backend;
                  ScopedTestBackend scoped(&backend);

                  auto dispatcher = makeDispatcher();
                  const auto run  = [&dispatcher](const std::string &request) {
                      return json::parse(dispatcher->execute(request));
                  };
                  TestClient client(6191);
                  const int tid      = client.tid;
                  const auto release = [&run, tid] {
                      const auto waiter = waiter_of(run("5 ."), tid);
                      ASSERT_FALSE(waiter.is_null());
                      EXPECT_TRUE(waiter["releasable"].as<bool>()) << waiter;
                      EXPECT_TRUE(run("9 . " + waiter["id"].as<std::string>())["ok"].as<bool>());
                  };
                  consent_handler((std::to_string(tid) + " /partial").c_str());
                  EXPECT_EQ(client.reply(50ms), std::nullopt);
                  release();
                  EXPECT_EQ(client.reply(), 0); // for this call only
                  EXPECT_TRUE(run("8 . /partial")["ok"].as<bool>());
                  EXPECT_EQ(client.reply(300ms), std::nullopt);
                  const auto deadline = std::chrono::steady_clock::now() + 5s;
                  while (!waiter_of(run("5 ."), tid).is_null() &&
                         std::chrono::steady_clock::now() < deadline) {
                      std::this_thread::sleep_for(5ms);
                  }

                  std::ofstream(root / "more") << "abc";
                  capio_cl_engine->setCommitRule("/more", capiocl::commitRules::ON_CLOSE);
                  fs_storage_manager->addFileToPid(client_manager->getPid(tid), 5, "/more");
                  read_fs_handler((std::to_string(tid) + " 5 10").c_str());
                  EXPECT_EQ(client.reply(50ms), std::nullopt);
                  release();
                  EXPECT_EQ(client.reply(), 0); // it reads the 3 bytes, and asks again
                  fs::remove_all(root);
              }),
              0);
}

/// @brief A released client may close the file and remove it: the thread that still waits for it
/// ends
TEST_F(ControlDispatcherTest, AFileIsRemovedWhileAReleasedReadWaitsForIt) {
    const std::string path = "/removed after the release";
    for (const std::string fire : {capiocl::fireRules::UPDATE, capiocl::fireRules::NO_UPDATE}) {
        capio_cl_engine->setFireRule(path, fire);
        TestClient client(6183);
        storage_manager->addFile(path, 0).createBuffer(path, true);
        storage_manager->addFileToTid(client.tid, 5, path, 0);
        handle_local_read(client.tid, 5, 10, false);
        const auto id = waiter_of(run("5 ."), client.tid)["id"].as<std::string>();
        EXPECT_TRUE(run("9 . " + id)["ok"].as<bool>());
        EXPECT_EQ(client.reply(), 0);

        auto removal = std::async(std::launch::async, [&path] { storage_manager->remove(path); });
        if (removal.wait_for(5s) != std::future_status::ready) {
            std::cerr << "the removal waits for ever" << std::endl;
            std::_Exit(1); // nothing can wake it
        }
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!waiter_of(run("5 ."), client.tid).is_null()) {
            ASSERT_LT(std::chrono::steady_clock::now(), deadline) << "the thread still waits";
            std::this_thread::sleep_for(1ms);
        }
        EXPECT_EQ(client.reply(50ms), std::nullopt);
    }
}

TEST_F(ControlDispatcherTest, ReleaseNeedsAWaiter) {
    EXPECT_EQ(run("9 .")["error"].as<std::string>(), "expected the number of a waiter");
    EXPECT_EQ(run("9 . x")["error"].as<std::string>(), "expected the number of a waiter");
    EXPECT_FALSE(run("9 . 999999999")["ok"].as<bool>());
}

/*
 * In a child: the root of the server is set once.
 */
TEST(ControlDiskTest, TheFilesUnderTheRootAreListedReadAndCommitted) {
    EXPECT_EQ(run_in_child([] {
                  namespace fs = std::filesystem;
                  const fs::path top =
                      fs::temp_directory_path() / ("capio-control-" + std::to_string(getpid()));
                  const fs::path root = top / "root";
                  fs::create_directories(root / "in");
                  std::ofstream(top / "secret") << "out";
                  std::ofstream(root / "in" / "a file") << "abc";
                  fs::create_symlink(top / "secret", root / "link");
                  fs::create_symlink(root / "in", root / "inside");
                  ASSERT_EQ(mkfifo((root / "fifo").c_str(), 0600), 0);
                  ASSERT_TRUE(fs_root().set(root));
                  capio_cl_engine->startFileSystemMonitor(root, root);
                  RecordingBackend backend;
                  ScopedTestBackend scoped(&backend);

                  auto dispatcher = makeDispatcher();
                  const auto run  = [&dispatcher](const std::string &request) {
                      return json::parse(dispatcher->execute(request));
                  };
                  const auto listed = run("4 . /in/")["data"]["fs"];
                  ASSERT_EQ(listed.size(), 1U);
                  EXPECT_EQ(listed[0], json::parse(R"({"path":"/in/a file","directory":false,
                                                       "committed":false,"size":3})"));
                  const auto bytes = run("12 . 1 9 /in/a file")["data"];
                  EXPECT_EQ(bytes["held"].as<std::string>(), "disk");
                  EXPECT_EQ(bytes["size"].as<int>(), 3);
                  EXPECT_EQ(bytes["pieces"], json::parse(R"([{"offset":1,"hex":"6263"}])"));
                  EXPECT_TRUE(run("12 . 0 9 /inside/a file")["ok"].as<bool>());
                  for (const std::string path : {"/link", "/../secret", "/in/../../secret"}) {
                      EXPECT_EQ(run("12 . 0 9 " + path)["error"].as<std::string>(),
                                path + " is outside CAPIO_DIR");
                      EXPECT_FALSE(run("8 . " + path)["ok"].as<bool>()) << path;
                  }
                  EXPECT_FALSE(run("12 . 0 9 /fifo")["ok"].as<bool>());
                  EXPECT_FALSE(run("12 . 0 9 /in")["ok"].as<bool>());

                  EXPECT_TRUE(run("8 . /in/a file")["ok"].as<bool>());
                  const auto after = run("4 . /in/")["data"]["fs"];
                  ASSERT_EQ(after.size(), 1U); // without the token of the commit
                  EXPECT_TRUE(after[0]["committed"].as<bool>());
                  fs::remove_all(top);
              }),
              0);
}

TEST_F(ControlDispatcherTest, ConfigHidesTheSecrets) {
    const ScopedConfiguration config({"capio.control.token=se\"cret", "capio.cache.lines=12",
                                      "capio.backend.config.tailnet.auth_key=secret",
                                      "capiocl.new.api_key=secret"});
    const auto text   = dispatcher->execute("11 .");
    const auto values = json::parse(text)["data"];
    EXPECT_EQ(text.find("cret"), std::string::npos) << text;
    EXPECT_EQ(values["capio.control.token"].as<std::string>(), "<hidden>");
    EXPECT_EQ(values["capio.backend.config.tailnet.auth_key"].as<std::string>(), "<hidden>");
    EXPECT_EQ(values["capio.cache.lines"].as<int>(), 12);
    EXPECT_FALSE(values["capio.control.enabled"].as<bool>());
    EXPECT_TRUE(values["capio.discovery.config.fs.token_directory"].is_string());
}

TEST_F(ControlDispatcherTest, ConfigTellsThatASecretIsNotSet) {
    EXPECT_EQ(run("11 .")["data"]["capio.control.token"].as<std::string>(), "");
}

/*
 * In a child: the first handshake fixes the variant of the workflow for the whole process.
 */
TEST(ControlHandshakeTest, TheHandshakeTellsTheVariantOfTheClient) {
    EXPECT_EQ(run_in_child([] {
                  handshake_named_handler("7101 7100 app 0 F /tmp");
                  const auto clients = client_manager->clients();
                  const auto client =
                      std::find_if(clients.begin(), clients.end(),
                                   [](const ConnectedClient &one) { return one.tid == 7101; });
                  ASSERT_NE(client, clients.end());
                  EXPECT_EQ(client->variant, CAPIO_VARIANT_FS);
                  EXPECT_EQ(client->pid, 7100);
                  client_manager->removeClient(7101);
              }),
              0);
}

/*
 * In a child, with a manager that reads the configuration. The one of the other tests is not
 * deleted: that would unlink the queues that the parent still uses.
 */
TEST(ControlHistoryTest, TheHistoryKeepsTheClientsThatLeft) {
    EXPECT_EQ(run_in_child([] {
                  const ScopedConfiguration config({"capio.control.enabled=true"});
                  client_manager = new ClientManager();
                  client_manager->registerClient(7201, "first", false, 7200, CAPIO_VARIANT_FS);
                  client_manager->registerClient(7202, "second");
                  client_manager->removeClient(7201);
                  client_manager->registerClient(7202, "exec"); // the same thread, after an exec
                  EXPECT_EQ(client_manager->clients().at(0).app_name, "exec");
                  RecordingBackend backend;
                  ScopedTestBackend scoped(&backend);

                  auto dispatcher    = makeDispatcher();
                  const auto history = json::parse(dispatcher->execute("10 ."))["data"];
                  ASSERT_EQ(history.size(), 3U);
                  EXPECT_EQ(history[0]["app"].as<std::string>(), "first");
                  EXPECT_EQ(history[0]["pid"].as<int>(), 7200);
                  EXPECT_EQ(history[0]["variant"].as<std::string>(), "fs");
                  EXPECT_GT(history[0]["connected_ms"].as<long>(), 1'700'000'000'000);
                  EXPECT_GE(history[0]["disconnected_ms"].as<long>(),
                            history[0]["connected_ms"].as<long>());
                  EXPECT_EQ(history[1]["app"].as<std::string>(), "second");
                  EXPECT_FALSE(history[1]["disconnected_ms"].is_null());
                  EXPECT_EQ(history[2]["app"].as<std::string>(), "exec");
                  EXPECT_TRUE(history[2]["disconnected_ms"].is_null());

                  for (int i = 0; i < 4100; ++i) {
                      client_manager->registerClient(7202, std::to_string(i));
                  }
                  EXPECT_EQ(client_manager->history().size(), 4096U); // it forgets the oldest
                  EXPECT_EQ(client_manager->history().back().app_name, "4099");
                  client_manager->removeClient(7202);
              }),
              0);
}

/// @brief A monitor reads the clients while the request thread changes them
TEST(ControlHistoryTest, TheClientsAreReadWhileTheyChange) {
    const auto others = client_manager->getConnectedPosixClients();
    std::atomic_bool done{false};
    std::thread monitor([&] {
        while (!done) {
            for (const auto &client : client_manager->clients()) {
                EXPECT_TRUE(client.tid != 7301 || client.app_name == "changing");
            }
            EXPECT_LE(client_manager->getConnectedPosixClients(), others + 1);
        }
    });
    for (int i = 0; i < 200; ++i) {
        client_manager->registerClient(7301, "changing");
        client_manager->registerProducedFile(7301, "/changing/" + std::to_string(i));
        client_manager->renameProducedFiles("/changing", "/changed");
        client_manager->forgetProducedFiles("/changed");
        client_manager->removeClient(7301);
    }
    done = true;
    monitor.join();
}

/// @brief Makes @p service the one of the server for the scope
class ScopedControlService {
  public:
    explicit ScopedControlService(ControlService *service) { control_service = service; }
    ~ScopedControlService() { control_service = nullptr; }
    ScopedControlService(const ScopedControlService &)            = delete;
    ScopedControlService &operator=(const ScopedControlService &) = delete;
};

/*
 * The backend records what the server sends, and gives it the payload of what it receives.
 */
TEST(ControlRelayTest, ARequestOfAnotherServerIsAnswered) {
    MonitoredBackend network;
    const ScopedTestBackend scoped(&network);
    network.incoming_file = "ppppp";
    remote_control_handler(RemoteRequest(std::string("0020 9 5 7 ."), "peer"));
    ASSERT_TRUE(network.message(0).has_value());
    EXPECT_EQ(network.message(0)->second, "peer");
    EXPECT_EQ(network.message(0)->first.rfind("0021 9 ", 0), 0U);
    EXPECT_NE(network.file(0).find("not enabled"), std::string::npos); // the service is off
    EXPECT_EQ(network.received, 1); // the payload is read anyway: the next request is after it

    const ScopedConfiguration config({"capio.control.token=secret"});
    ControlService service{*backend, RuntimeConfiguration::get()};
    attachDispatcher(service);
    const ScopedControlService running(&service);
    remote_control_handler(RemoteRequest(std::string("0020 10 5 7 ."), "peer"));
    ASSERT_TRUE(network.message(1).has_value());
    EXPECT_EQ(json::parse(network.file(1))["data"]["received"].as<int>(), 5);

    remote_control_handler(RemoteRequest(std::string("0020 x"), "peer")); // it is ignored
    remote_control_handler(RemoteRequest(std::string("0020 1 -1 7 ."), "peer"));
    EXPECT_FALSE(network.message(2, 100ms).has_value());
}

TEST(ControlRelayTest, TheReplyOfAnotherServerReachesTheRequest) {
    MonitoredBackend network;
    const ScopedTestBackend scoped(&network);
    const ScopedConfiguration config({"capio.control.token=secret"});
    ControlService service{*backend, RuntimeConfiguration::get()};
    attachDispatcher(service);
    const ScopedControlService running(&service);
    network.incoming_file = R"({"ok":true})";
    const auto size       = " " + std::to_string(network.incoming_file.size());
    std::thread listener([&] {
        const auto message = network.message(0);
        ASSERT_TRUE(message.has_value());
        const auto id = request_number(message->first);
        remote_control_reply_handler(RemoteRequest("0021 " + id + size, "other"));
    });
    EXPECT_EQ(service.dispatcher()->execute("1 other"), network.incoming_file);
    listener.join();
    remote_control_reply_handler(RemoteRequest("0021 99" + size, "other")); // nobody waits
    EXPECT_EQ(network.received, 2);
    remote_control_reply_handler(RemoteRequest(std::string("0021 x"), "other"));
    EXPECT_EQ(network.received, 2);
}

class ControlServiceTest : public testing::Test {
  protected:
    const ScopedConfiguration config{{"capio.control.token=a secret"}};
    MonitoredBackend monitored;
    ScopedTestBackend scoped{&monitored};
    ControlService service{*backend, RuntimeConfiguration::get()};

    ControlServiceTest() { attachDispatcher(service); }
};

TEST_F(ControlServiceTest, ServesTheRequestsOfAConnection) {
    EXPECT_LT(service.connect(), 0); // not before it starts
    service.start();
    service.start(); // once only
    const int fd = service.connect();
    ASSERT_GE(fd, 0);
    EXPECT_TRUE(ask(fd, "0 . a secret")["ok"].as<bool>());
    EXPECT_TRUE(ask(fd, "1 .")["ok"].as<bool>());
    EXPECT_FALSE(ask(fd, "99 .")["ok"].as<bool>()); // an error does not close it
    EXPECT_TRUE(ask(fd, "2 .")["ok"].as<bool>());
    service.stop();
    service.stop();
    EXPECT_TRUE(is_closed(fd));
    close(fd);
    EXPECT_LT(service.connect(), 0);
}

TEST_F(ControlServiceTest, NothingIsAnsweredBeforeTheToken) {
    service.start();
    for (const std::string request :
         {"1 .", "2 .", "11 .", "0", "0 .", "0 . ", "0 . a", "0 . a secre", "0 . a secret ",
          "0 . a secretx", "0 . A SECRET", "", "00 . a secret"}) {
        const int fd     = service.connect();
        const auto reply = ask(fd, request);
        ASSERT_TRUE(reply.is_object()) << request;
        EXPECT_FALSE(reply["ok"].as<bool>()) << request;
        EXPECT_FALSE(reply.contains("data")) << request;
        EXPECT_TRUE(is_closed(fd)) << request;
        close(fd);
    }
}

TEST_F(ControlServiceTest, AMalformedFrameClosesTheConnection) {
    service.start();
    const auto send_size = [](const int fd, const std::uint32_t size) {
        const std::uint32_t bytes = htonl(size);
        EXPECT_EQ(send(fd, &bytes, sizeof(bytes), MSG_NOSIGNAL), 4);
    };
    int fd = service.connect();
    send_size(fd, CAPIO_CONTROL_MAX_REQUEST_SIZE + 1);
    EXPECT_TRUE(is_closed(fd));
    close(fd);

    fd = service.connect(); // also once the token was accepted
    EXPECT_TRUE(ask(fd, "0 . a secret")["ok"].as<bool>());
    send_size(fd, 0xffffffffU);
    EXPECT_TRUE(is_closed(fd));
    close(fd);

    fd = service.connect(); // the monitor leaves in the middle of a frame
    send_size(fd, 100);
    EXPECT_EQ(send(fd, "0 .", 3, MSG_NOSIGNAL), 3);
    shutdown(fd, SHUT_WR);
    EXPECT_TRUE(is_closed(fd));
    close(fd);

    fd = service.connect(); // and the others are still served
    EXPECT_TRUE(ask(fd, "0 . a secret")["ok"].as<bool>());
    close(fd);
}

TEST_F(ControlServiceTest, TheConnectionsServedAtOnceAreLimited) {
    service.start();
    std::vector<int> open;
    for (int fd = service.connect(); fd >= 0 && open.size() < 100; fd = service.connect()) {
        open.push_back(fd);
    }
    EXPECT_EQ(open.size(), 32U);
    for (const int fd : open) {
        close(fd);
    }
}

TEST(ControlServiceStartTest, DisabledFactoryDoesNotCreateTheService) {
    const ScopedConfiguration config(std::vector<std::string>{});
    const ScopedControlService scoped(nullptr);

    ControlService::make();

    EXPECT_EQ(control_service, nullptr);
}

TEST(ControlServiceStartTest, MonitorsNeedAToken) {
    MonitoredBackend monitored;
    const ScopedTestBackend scoped(&monitored);
    EXPECT_THROW(ControlService(*backend, RuntimeConfiguration::get()), std::runtime_error);
}

TEST(ControlServiceStartTest, ItListensInTheNetworkOfTheBackend) {
    NetworkBackend network;
    const ScopedTestBackend scoped(&network);
    EXPECT_THROW(ControlService(*backend, RuntimeConfiguration::get()),
                 std::runtime_error);                                 // no token
    const ScopedConfiguration config({"capio.control.token=secret"}); // the port has a default
    ControlService service{*backend, RuntimeConfiguration::get()};
    attachDispatcher(service);
    service.start();
    EXPECT_EQ(network.asked_port, static_cast<unsigned int>(CAPIO_CONTROL_TAILNET_DEFAULT_PORT));
    const int fd    = network.dial();
    const int other = network.dial();
    EXPECT_FALSE(ask(other, "0 . wrong")["ok"].as<bool>());
    EXPECT_TRUE(ask(fd, "0 . secret")["ok"].as<bool>());
    EXPECT_TRUE(ask(fd, "1 .")["ok"].as<bool>());
    service.stop();
    EXPECT_TRUE(is_closed(fd));
    close(fd);
    close(other);
}

/*
 * The recording backend, as 'none' and 'mpi', lets no monitor in and has no network of its own.
 */
TEST(ControlServiceStartTest, ABackendWithoutMonitorsOnlyWarns) {
    RecordingBackend recording;
    const ScopedTestBackend scoped(&recording);
    ControlService service{*backend, RuntimeConfiguration::get()};
    service.start(); // it needs no token
    EXPECT_LT(service.connect(), 0);
}

TEST(ControlServiceStartTest, APortThatIsTakenStopsOnlyTheService) {
    struct TakenPort : NetworkBackend {
        int listenService(unsigned int) override { return -1; }
    } network;
    const ScopedTestBackend scoped(&network);
    const ScopedConfiguration config({"capio.control.token=secret"});
    ControlService service{*backend, RuntimeConfiguration::get()};
    service.start();
    EXPECT_LT(service.connect(), 0);
}
