#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <chrono>
#include <future>
#include <map>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

#include "child.hpp"
#include "common/control.hpp"
#include "common/requests.hpp"
#include "control/control_relay.hpp"
#include "control/control_requests.hpp"
#include "control/control_service.hpp"
#include "control/json_writer.hpp"
#include "handlers.hpp"
#include "remote/handlers/control.hpp"
#include "remote/home_node_service.hpp"
#include "storage/manager.hpp"
#include "test_backend.hpp"
#include "utils/common.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/thread_manager.hpp"

extern StorageManager *storage_manager;

namespace {

using namespace std::chrono_literals;

/// @brief The reads and writes of frames of the service, for the side of a monitor
struct Frames : ControlService {
    using ControlService::readFrame;
    using ControlService::writeFrame;
};

/// @brief Send @p request on @p fd and read its reply, "" if the connection closed
std::string ask(const int fd, const std::string &request) {
    if (!Frames::writeFrame(fd, request)) {
        return {};
    }
    std::string reply;
    return Frames::readFrame(fd, reply, CAPIO_CONTROL_MAX_FRAME_SIZE) ? reply : std::string{};
}

/// @brief A connection to the Unix socket at @p path, -1 if it fails
int connect_unix(const std::string &path) {
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::strncpy(address.sun_path, path.c_str(), sizeof(address.sun_path) - 1);
    if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/// @brief A connection to port @p port of the loopback, -1 if it fails
int connect_tcp(const int port) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family      = AF_INET;
    address.sin_port        = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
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

/// @brief A socket path of its own for each test
std::string socket_path() {
    return "/tmp/capio_control_test_" + std::to_string(getpid()) + "_" +
           testing::UnitTest::GetInstance()->current_test_info()->name() + ".sock";
}

/// @brief The id of the control request that @p message carries, -1 if it carries none
long request_id(const std::string &message) {
    long id  = -1;
    int code = -1;
    sscanf(message.c_str(), "%04d %ld", &code, &id);
    return code == CAPIO_SERVER_REQUEST_CONTROL ? id : -1;
}

bool contains(const std::string &text, const std::string &part) {
    return text.find(part) != std::string::npos;
}

} // namespace

TEST(JsonWriterTest, WritesNestedValuesWithCommasAndEscapes) {
    JsonWriter json;
    json.beginObject()
        .key("s")
        .value("a\"b\\c\n\x01")
        .key("n")
        .value(-3)
        .key("b")
        .value(true)
        .key("d")
        .value(1.5)
        .key("inf")
        .value(1.0 / 0.0)
        .key("a")
        .beginArray()
        .value(1UL)
        .null()
        .raw("{\"x\":1}")
        .endArray()
        .key("e")
        .beginObject()
        .endObject()
        .endObject();
    EXPECT_EQ(json.str(), "{\"s\":\"a\\\"b\\\\c\\n\\u0001\",\"n\":-3,\"b\":true,\"d\":1.5,"
                          "\"inf\":null,\"a\":[1,null,{\"x\":1}],\"e\":{}}");
}

class ControlRequestsTest : public testing::Test {
  protected:
    RecordingBackend recording;
    ScopedTestBackend scoped{&recording};
    ControlRelay relay{200ms};
    ControlRequests requests{relay};

    /// @brief Answer the @p index-th relayed request with @p reply, on another thread
    std::thread answer(const size_t index, const std::string &reply) {
        return std::thread([this, index, reply] {
            const auto message = recording.message(index);
            ASSERT_TRUE(message.has_value());
            EXPECT_TRUE(relay.answer(request_id(message->first), reply));
        });
    }
};

TEST_F(ControlRequestsTest, AnInvalidCodeIsAnError) {
    EXPECT_TRUE(contains(requests.execute("99 ."), "\"ok\":false"));
    EXPECT_TRUE(contains(requests.execute("x ."), "invalid request code"));
}

TEST_F(ControlRequestsTest, HelloAndInfoTellWhatTheServerIs) {
    EXPECT_TRUE(contains(requests.execute("0 . token"), "\"protocol\":1"));
    const auto info = requests.execute("1 .");
    EXPECT_TRUE(contains(info, "\"ok\":true"));
    EXPECT_TRUE(contains(info, "\"version\":\"" CAPIO_VERSION "\""));
    EXPECT_TRUE(contains(info, "\"pid\":" + std::to_string(getpid())));
    EXPECT_TRUE(contains(requests.execute("1"), "\"ok\":true")); // the target defaults to here
}

TEST_F(ControlRequestsTest, PeersListTheNodesOfTheBackend) {
    const auto peers = requests.execute("2 .");
    EXPECT_TRUE(contains(peers, "\"nodes\":["));
    EXPECT_TRUE(contains(peers, "\"status\":null")); // only the tailnet backend has one
}

TEST_F(ControlRequestsTest, ClientsListTheirAppAndTheirFiles) {
    TestClient client(6161);
    client_manager->registerProducedFile(client.tid, "/control/produced");
    const auto clients = requests.execute("3 .");
    EXPECT_TRUE(contains(clients, "{\"tid\":6161,\"pid\":6161,\"app\":\"test-client\","
                                  "\"variant\":\"unknown\",\"kind\":\"\","
                                  "\"produced\":[\"/control/produced\"]}"));

    // what the handshake says the client is
    client_manager->registerClient(6163, "py", false, 6163, CAPIO_VARIANT_MEMORY,
                                   CAPIO_CLIENT_KIND_PYCAPIO);
    EXPECT_TRUE(contains(requests.execute("3 ."),
                         "\"app\":\"py\",\"variant\":\"memory\",\"kind\":\"pycapio\""));
    client_manager->removeClient(6163);
}

TEST_F(ControlRequestsTest, FilesAreListedByPrefixAndCommittedByHand) {
    storage_manager->addFile("/control files/a", 0);
    storage_manager->addFile("/other/b", 0);
    const auto files = requests.execute("4 . /control files");
    EXPECT_TRUE(contains(files, "\"path\":\"/control files/a\""));
    EXPECT_FALSE(contains(files, "/other/b"));
    EXPECT_TRUE(contains(files, "\"committed\":false"));

    EXPECT_TRUE(contains(requests.execute("8 . /control files/a"), "\"held\":true"));
    EXPECT_TRUE(storage_manager->get("/control files/a").isCommitted());
    EXPECT_TRUE(contains(requests.execute("8 . /control files/missing"), "\"held\":false"));
    EXPECT_TRUE(contains(requests.execute("8 . relative"), "\"ok\":false"));
    storage_manager->remove("/control files/a");
    storage_manager->remove("/other/b");
}

TEST_F(ControlRequestsTest, ReadReturnsTheBytesThatAreHereAndDoesNotWaitForTheOthers) {
    const std::string path = "/control/some bytes";
    CapioFile &file        = storage_manager->addFile(path, 0);
    EXPECT_TRUE(contains(requests.execute("12 . 0 16 " + path), "\"pieces\":[]"));
    file.createBuffer(path, true);
    file.read(std::string_view("ab\n\xff"), 0);
    file.read(std::string_view("yz"), 10); // [4, 10) is a hole
    const auto reply = requests.execute("12 . 0 16 " + path);
    EXPECT_TRUE(contains(reply, "\"held\":\"memory\",\"size\":12,\"offset\":0,\"count\":16"));
    EXPECT_TRUE(contains(reply, "\"pieces\":[{\"offset\":0,\"hex\":\"61620aff\"},"
                                "{\"offset\":10,\"hex\":\"797a\"}]"));
    EXPECT_TRUE(contains(requests.execute("12 . 1 2 " + path),
                         "\"pieces\":[{\"offset\":1,\"hex\":\"620a\"}]"));
    EXPECT_TRUE(contains(requests.execute("12 . 99 2 " + path), "\"pieces\":[]"));
    // no more than the limit, whatever is asked
    EXPECT_TRUE(contains(requests.execute("12 . 0 999999999 " + path),
                         "\"count\":" + std::to_string(CAPIO_CONTROL_MAX_READ_SIZE)));
    storage_manager->remove(path);
}

TEST_F(ControlRequestsTest, ReadRefusesWhatIsNotAFileHere) {
    for (const std::string args : {"", "0", "0 16", "-1 16 /a", "0 0 /a", "0 16 relative"}) {
        EXPECT_TRUE(contains(requests.execute("12 . " + args), "READ needs")) << args;
    }
    EXPECT_TRUE(contains(requests.execute("12 . 0 16 /control/missing"), "\"ok\":false"));
    EXPECT_TRUE(contains(requests.execute("12 . 0 16 /../../../../../etc/passwd"), "\"ok\":false"));
    storage_manager->addDirectory("/control-directory");
    EXPECT_TRUE(contains(requests.execute("12 . 0 16 /control-directory"), "is a directory"));
    storage_manager->remove("/control-directory");
}

TEST_F(ControlRequestsTest, AWaiterIsListedAndReleasedAnsweringItsClient) {
    TestClient client(6262);
    std::promise<void> wake;
    std::promise<void> ended;
    ASSERT_TRUE(thread_manager().startWaiter(
        ThreadLabel("open of /control/w by 6262: its creation")
            .releasedBy(client.tid, [] { client_manager->replyToClient(6262, 1); }),
        [woken = wake.get_future().share(), &ended] {
            woken.wait();
            client_manager->replyToClient(6262, 0); // dropped: the waiter was released
            ended.set_value();
        }));
    std::uint64_t id = 0;
    for (const auto &thread : thread_manager().running()) {
        if (thread.client == client.tid) {
            id = thread.id;
        }
    }
    ASSERT_NE(id, 0U);
    const auto waiters = requests.execute("5 .");
    EXPECT_TRUE(contains(waiters, "\"id\":" + std::to_string(id)));
    EXPECT_TRUE(contains(waiters, "\"app\":\"test-client\""));
    EXPECT_TRUE(contains(waiters, "\"releasable\":true"));

    EXPECT_TRUE(contains(requests.execute("9 . " + std::to_string(id)), "\"released\":"));
    EXPECT_EQ(client.reply(), 1);
    EXPECT_TRUE(contains(requests.execute("9 . " + std::to_string(id)), "cannot be released"));
    EXPECT_TRUE(contains(requests.execute("9 . 0"), "needs the id"));

    wake.set_value();
    ended.get_future().wait();
    EXPECT_EQ(client.reply(100ms), std::nullopt);
    // the waiter ends right after its last reply
    std::this_thread::sleep_for(20ms);
    EXPECT_TRUE(contains(requests.execute("9 . " + std::to_string(id)), "no waiter"));
}

TEST_F(ControlRequestsTest, ARequestForAnotherServerIsRelayedOverTheBackend) {
    auto answering = answer(0, "{\"ok\":true,\"node\":\"other\",\"data\":1}");
    EXPECT_EQ(requests.execute("1 other"), "{\"ok\":true,\"node\":\"other\",\"data\":1}");
    answering.join();
    const auto message = recording.message(0);
    ASSERT_TRUE(message.has_value());
    EXPECT_EQ(message->second, "other");
    EXPECT_TRUE(contains(message->first, " 0 1 . ")); // id, no payload, then the request
}

TEST_F(ControlRequestsTest, AServerThatDoesNotAnswerTimesOut) {
    EXPECT_TRUE(contains(requests.execute("1 silent"), "did not answer"));
    EXPECT_FALSE(relay.answer(12345, "{}")); // nobody waits for it
}

TEST_F(ControlRequestsTest, PingAndProbeTimeTheLinkToAnotherServer) {
    EXPECT_TRUE(contains(requests.execute("6 ."), "\"pong\":true"));
    EXPECT_TRUE(contains(requests.execute("7 ."), "\"received\":0"));

    std::thread pongs([this] {
        for (size_t i = 0; i < 2; ++i) {
            const auto message = recording.message(i);
            ASSERT_TRUE(message.has_value());
            relay.answer(request_id(message->first), "{\"ok\":true,\"data\":{\"pong\":true}}");
        }
    });
    const auto ping = requests.execute("6 . other 2");
    pongs.join();
    EXPECT_TRUE(contains(ping, "\"rounds\":2"));
    EXPECT_TRUE(contains(ping, "\"rtt_us_median\":"));

    std::thread probed([this] {
        const auto ping_message = recording.message(2);
        ASSERT_TRUE(ping_message.has_value());
        relay.answer(request_id(ping_message->first), "{\"ok\":true,\"data\":{\"pong\":true}}");
        const auto probe_message = recording.message(3);
        ASSERT_TRUE(probe_message.has_value());
        relay.answer(request_id(probe_message->first),
                     "{\"ok\":true,\"data\":{\"received\":1000}}");
    });
    const auto probe = requests.execute("7 . other 1000");
    probed.join();
    EXPECT_TRUE(contains(probe, "\"bytes\":1000"));
    EXPECT_TRUE(contains(probe, "\"mbit_s\":"));
    EXPECT_EQ(recording.file(0).size(), 1000U); // only the probe is sent with send_file
    EXPECT_TRUE(
        contains(requests.execute("7 . " + std::string(backend->get_node_name().c_str()) + "x 10"),
                 "did not answer"));
}

TEST_F(ControlRequestsTest, TheRemoteHandlersReadTheirPayloadAndReply) {
    // control_service is off here: the server answers that it is
    recording.incoming_file = std::string(5, 'p');
    remote_control_handler(RemoteRequest(std::string("0020 9 5 7 ."), "peer"));
    const auto reply = recording.message(0);
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->second, "peer");
    EXPECT_TRUE(contains(reply->first, "0021 9 "));
    EXPECT_TRUE(contains(recording.file(0), "not enabled"));

    recording.incoming_file = "{\"ok\":true}";
    EXPECT_NO_THROW(remote_control_reply_handler(RemoteRequest(
        std::string("0021 3 ") + std::to_string(recording.incoming_file.size()), "peer")));
    EXPECT_NO_THROW(remote_control_handler(RemoteRequest(std::string("0020 x"), "peer")));
    EXPECT_NO_THROW(remote_control_reply_handler(RemoteRequest(std::string("0021 x"), "peer")));
}

class ControlServiceTest : public testing::Test {
  protected:
    RecordingBackend recording;
    ScopedTestBackend scoped{&recording};
};

TEST_F(ControlServiceTest, ServesTheRequestsOfItsSocket) {
    const ScopedConfiguration config({"capio.control.socket=" + socket_path()});
    ControlService service;
    service.start();
    service.start(); // once only
    EXPECT_EQ(service.socketPath(), socket_path());
    EXPECT_EQ(service.tcpPort(), 0);
    const int fd = connect_unix(socket_path());
    ASSERT_GE(fd, 0);
    EXPECT_TRUE(contains(ask(fd, "1 ."), "\"ok\":true"));
    EXPECT_TRUE(contains(ask(fd, "5 ."), "\"ok\":true"));
    close(fd);
    service.stop();
    service.stop();
    EXPECT_LT(connect_unix(socket_path()), 0); // the socket is gone
}

TEST_F(ControlServiceTest, WithATokenTheFirstRequestIsHello) {
    const ScopedConfiguration config(
        {"capio.control.socket=" + socket_path(), "capio.control.token=secret"});
    ControlService service;
    service.start();

    int fd = connect_unix(socket_path());
    EXPECT_TRUE(contains(ask(fd, "1 ."), "send HELLO"));
    EXPECT_EQ(ask(fd, "1 ."), ""); // closed
    close(fd);

    fd = connect_unix(socket_path());
    EXPECT_TRUE(contains(ask(fd, "0 . wrong"), "send HELLO"));
    close(fd);

    fd = connect_unix(socket_path());
    EXPECT_TRUE(contains(ask(fd, "0 . secret"), "\"protocol\":1"));
    EXPECT_TRUE(contains(ask(fd, "1 ."), "\"ok\":true"));
    close(fd);
}

TEST_F(ControlServiceTest, TcpNeedsAToken) {
    {
        const ScopedConfiguration config(
            {"capio.control.socket=" + socket_path(), "capio.control.address=127.0.0.1:0"});
        ControlService service;
        EXPECT_THROW(service.start(), std::runtime_error);
    }
    const ScopedConfiguration config({"capio.control.socket=" + socket_path(),
                                      "capio.control.address=127.0.0.1:0",
                                      "capio.control.token=secret"});
    ControlService service;
    service.start();
    ASSERT_GT(service.tcpPort(), 0);
    const int fd = connect_tcp(service.tcpPort());
    ASSERT_GE(fd, 0);
    EXPECT_TRUE(contains(ask(fd, "1 ."), "send HELLO")); // always over the network
    close(fd);
    const int fd2 = connect_tcp(service.tcpPort());
    EXPECT_TRUE(contains(ask(fd2, "0 . secret"), "\"ok\":true"));
    EXPECT_TRUE(contains(ask(fd2, "3 ."), "\"ok\":true"));
    close(fd2);
}

TEST_F(ControlServiceTest, BadAddressesAndATailnetPortWithoutTheBackend) {
    {
        const ScopedConfiguration config({"capio.control.socket=" + socket_path(),
                                          "capio.control.address=nocolon",
                                          "capio.control.token=secret"});
        ControlService service;
        EXPECT_THROW(service.start(), std::runtime_error);
    }
    {
        const ScopedConfiguration config(
            {"capio.control.socket=/" + std::string(200, 'x') + "/too long.sock"});
        ControlService service;
        EXPECT_THROW(service.start(), std::runtime_error);
    }
    // The recording backend has no network of its own: the service runs on its socket only
    const ScopedConfiguration config({"capio.control.socket=" + socket_path(),
                                      "capio.control.tailnet_port=7602",
                                      "capio.control.token=secret"});
    ControlService service;
    EXPECT_NO_THROW(service.start());
    EXPECT_EQ(backend->acceptService(0), -1);
}

TEST_F(ControlServiceTest, ARelayedRequestRunsOnTheServiceOfThisServer) {
    const ScopedConfiguration config({"capio.control.socket=" + socket_path()});
    ControlService service;
    control_service = &service;
    remote_control_handler(RemoteRequest(std::string("0020 4 0 1 ."), "peer"));
    const auto reply = recording.message(0);
    control_service  = nullptr;
    ASSERT_TRUE(reply.has_value());
    EXPECT_TRUE(contains(reply->first, "0021 4 "));
    EXPECT_TRUE(contains(recording.file(0), "\"ok\":true"));

    // and the reply to a request it relayed reaches its relay
    std::thread asking(
        [&service] { EXPECT_EQ(service.relay().ask("peer", "1 ."), "{\"ok\":true}"); });
    const auto relayed = recording.message(1);
    ASSERT_TRUE(relayed.has_value());
    recording.incoming_file = "{\"ok\":true}";
    control_service         = &service;
    remote_control_reply_handler(RemoteRequest(std::string("0021 ") +
                                                   std::to_string(request_id(relayed->first)) +
                                                   " " + std::to_string(11),
                                               "peer"));
    control_service = nullptr;
    asking.join();
}

/*
 * In a child: the first handshake fixes the variant of the workflow for the whole process.
 */
TEST(ControlHandshakeTest, TheHandshakeTellsWhatTheClientIs) {
    EXPECT_EQ(run_in_child([] {
                  handshake_named_handler("7101 7100 py 0 M:pycapio ");
                  handshake_named_handler("7102 7100 legacy 0 M ");
                  handshake_named_handler("7103 7100 odd 0 M:a-future_lib.2 ");
                  handshake_named_handler("7104 7100 bad 0 M:! ");
                  std::map<pid_t, ClientInfo> clients;
                  for (auto &client : client_manager->clients()) {
                      clients.emplace(client.tid, client);
                  }
                  ASSERT_EQ(clients.count(7101), 1U);
                  EXPECT_EQ(clients.at(7101).kind, CAPIO_CLIENT_KIND_PYCAPIO);
                  EXPECT_EQ(clients.at(7101).variant, CAPIO_VARIANT_MEMORY);
                  EXPECT_EQ(clients.at(7101).pid, 7100);
                  EXPECT_EQ(clients.at(7102).kind, "");
                  EXPECT_EQ(clients.at(7102).variant, CAPIO_VARIANT_MEMORY);
                  EXPECT_EQ(clients.at(7103).kind, "a-future_lib.2");
                  EXPECT_EQ(clients.at(7104).kind, "");
                  for (const pid_t tid : {7101, 7102, 7103, 7104}) {
                      client_manager->removeClient(tid);
                  }
              }),
              0);
}

TEST(ControlHistoryTest, AServerWithTheControlServiceRemembersItsClients) {
    EXPECT_EQ(run_in_child([] {
                  RuntimeConfiguration::set(
                      RuntimeConfiguration(std::nullopt, {"capio.control.enabled=true"}));
                  // One that reads the configuration above. The other is not deleted: its
                  // destructor would unlink the queues that the parent process still uses
                  client_manager = new ClientManager();
                  client_manager->registerClient(7201, "first", false, 7200, CAPIO_VARIANT_FS,
                                                 CAPIO_CLIENT_KIND_POSIX_FS);
                  client_manager->registerClient(7202, "second");
                  client_manager->removeClient(7201);
                  client_manager->registerClient(7202, "second-exec"); // an exec
                  const auto history = client_manager->history();
                  ASSERT_EQ(history.size(), 3U);
                  EXPECT_EQ(history[0].app_name, "first");
                  EXPECT_EQ(history[0].kind, CAPIO_CLIENT_KIND_POSIX_FS);
                  EXPECT_TRUE(history[0].disconnected.has_value());
                  EXPECT_TRUE(history[1].disconnected.has_value()); // left with its exec
                  EXPECT_FALSE(history[2].disconnected.has_value());

                  RecordingBackend recording;
                  ScopedTestBackend scoped{&recording};
                  ControlRelay relay{100ms};
                  ControlRequests requests{relay};
                  const auto reply = requests.execute("10 .");
                  EXPECT_TRUE(contains(reply, "\"app\":\"first\",\"variant\":\"fs\","
                                              "\"kind\":\"posix-fs\""));
                  EXPECT_TRUE(contains(reply, "\"disconnected_ms\":null"));
                  client_manager->removeClient(7202);
              }),
              0);
}

TEST(ControlHistoryTest, AServerWithoutItRemembersNothing) {
    TestClient client(7301);
    EXPECT_TRUE(client_manager->history().empty());
}

TEST(ControlConfigTest, TheConfigurationIsJsonWithItsSecretsHidden) {
    const ScopedConfiguration config({"capio.control.token=secret", "capio.cache.lines=12"});
    const auto shown = RuntimeConfiguration::get().json(false);
    EXPECT_TRUE(contains(shown, "\"capio.control.token\":\"secret\""));
    EXPECT_TRUE(contains(shown, "\"capio.cache.lines\":12"));
    EXPECT_TRUE(contains(shown, "\"capio.control.enabled\":false"));
    EXPECT_TRUE(RuntimeConfiguration::isSecret("capio.control.token"));
    EXPECT_TRUE(RuntimeConfiguration::isSecret("capio.backend.config.tailnet.auth_key"));
    EXPECT_FALSE(RuntimeConfiguration::isSecret("capio.cache.lines"));

    RecordingBackend recording;
    ScopedTestBackend scoped{&recording};
    ControlRelay relay{100ms};
    ControlRequests requests{relay};
    const auto reply = requests.execute("11 .");
    EXPECT_TRUE(contains(reply, "\"capio.control.token\":\"<hidden>\""));
    EXPECT_FALSE(contains(reply, "secret"));
    EXPECT_TRUE(contains(reply, "\"capio.backend.config.tailnet.auth_key\":\"\"")); // empty
}

TEST_F(ControlRequestsTest, AWaiterForAHomeKeepsItsNameAndClientWhenReleasable) {
    TestClient client(6464);
    const std::filesystem::path path = "/control/home wait";
    std::promise<void> ran;
    after_home_is_known(
        "open", path, client.tid, "its creation", [&ran] { ran.set_value(); },
        [] { client_manager->replyToClient(6464, 1); });
    std::optional<ThreadManager::Running> waiter;
    for (const auto &thread : thread_manager().running()) {
        if (thread.client == client.tid) {
            waiter = thread;
        }
    }
    ASSERT_TRUE(waiter.has_value());
    EXPECT_EQ(waiter->name, "open of /control/home wait by 6464: its creation");
    EXPECT_TRUE(waiter->releasable);
    EXPECT_TRUE(contains(requests.execute("9 . " + std::to_string(waiter->id)), "\"released\":"));
    EXPECT_EQ(client.reply(), 1);

    // the waiter ends once the file has a home, before the backend of the test goes away
    home_node_service->setHome(path);
    ran.get_future().wait();
    std::this_thread::sleep_for(20ms);
    home_node_service->remove(path);
}
