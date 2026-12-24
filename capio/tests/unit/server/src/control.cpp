#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <chrono>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include <jsoncons/json.hpp>

#include "common/control.hpp"
#include "control/control_relay.hpp"
#include "control/control_requests.hpp"
#include "control/control_service.hpp"
#include "remote/handlers/control.hpp"
#include "test_backend.hpp"
#include "utils/runtime_configuration.hpp"
#include "utils/server_state.hpp"

namespace {

using jsoncons::json;
using namespace std::chrono_literals;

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

class ControlRequestsTest : public testing::Test {
  protected:
    NetworkBackend network;
    ScopedTestBackend scoped{&network};
    ControlRelay relay{300ms};
    ControlRequests requests{relay};

    json run(const std::string &request) const { return json::parse(requests.execute(request)); }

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

TEST_F(ControlRequestsTest, AnInvalidRequestIsAnError) {
    for (const std::string request :
         {"", " ", "99 .", "x .", "-1 .", "1x .", "4 .", "9 . 1", "13 ."}) {
        const auto reply = run(request);
        EXPECT_FALSE(reply["ok"].as<bool>()) << request;
        EXPECT_EQ(reply["error"].as<std::string>(), "invalid request code") << request;
    }
}

TEST_F(ControlRequestsTest, ARequestForThisServerIsNotRelayed) {
    EXPECT_TRUE(run("1 " + std::string(backend->get_node_name().c_str()))["ok"].as<bool>());
    EXPECT_TRUE(run("1")["ok"].as<bool>()); // the target defaults to here
    EXPECT_EQ(network.count(), 0U);
}

TEST_F(ControlRequestsTest, ARequestForAnotherServerIsRelayed) {
    const std::string reply = R"({"ok":true,"node":"other","data":1})";
    auto other              = others({reply});
    EXPECT_EQ(requests.execute("4 other /a  b c"), reply); // as it is
    other.join();
    const auto message = network.message(0);
    EXPECT_EQ(message->second, "other");
    EXPECT_EQ(message->first, "0020 1 0 4 . /a  b c");
}

TEST_F(ControlRequestsTest, AServerThatCannotAnswerIsAnError) {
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

TEST_F(ControlRequestsTest, StoppingEndsTheRequestsThatWait) {
    ControlRelay slow{1min};
    std::thread stopper([&] {
        EXPECT_TRUE(network.message(0).has_value());
        slow.stop();
    });
    EXPECT_THROW(slow.ask("other", "1 ."), std::runtime_error);
    stopper.join();
    EXPECT_THROW(slow.ask("other", "1 ."), std::runtime_error); // and the ones that come later
}

TEST_F(ControlRequestsTest, PingTimesTheRequestsToAnotherServer) {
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

TEST_F(ControlRequestsTest, ProbeTimesBytesToAnotherServer) {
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
    EXPECT_EQ(json::parse(requests.execute("7 .", 5))["data"]["received"].as<int>(), 5);
}

TEST_F(ControlRequestsTest, HelloAndInfoTellWhatTheServerIs) {
    EXPECT_EQ(run("0 .")["data"]["protocol"].as<int>(), CAPIO_CONTROL_PROTOCOL_VERSION);
    const auto info = run("1 .");
    EXPECT_EQ(info["node"].as<std::string>(), backend->get_node_name().c_str());
    EXPECT_EQ(info["data"]["version"].as<std::string>(), CAPIO_VERSION);
    EXPECT_EQ(info["data"]["pid"].as<int>(), getpid());
    EXPECT_EQ(info["data"]["backend"].as<std::string>(), "none");
    EXPECT_GE(info["data"]["uptime_s"].as<double>(), 0);
}

TEST_F(ControlRequestsTest, PeersListTheNodesAndTheStatusOfTheNetwork) {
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

TEST_F(ControlRequestsTest, ConfigHidesTheSecrets) {
    const ScopedConfiguration config({"capio.control.token=se\"cret", "capio.cache.lines=12",
                                      "capio.backend.config.tailnet.auth_key=secret",
                                      "capiocl.new.api_key=secret"});
    const auto text   = requests.execute("11 .");
    const auto values = json::parse(text)["data"];
    EXPECT_EQ(text.find("cret"), std::string::npos) << text;
    EXPECT_EQ(values["capio.control.token"].as<std::string>(), "<hidden>");
    EXPECT_EQ(values["capio.backend.config.tailnet.auth_key"].as<std::string>(), "<hidden>");
    EXPECT_EQ(values["capio.cache.lines"].as<int>(), 12);
    EXPECT_FALSE(values["capio.control.enabled"].as<bool>());
    EXPECT_TRUE(values["capio.discovery.config.fs.token_directory"].is_string());
}

TEST_F(ControlRequestsTest, ConfigTellsThatASecretIsNotSet) {
    EXPECT_EQ(run("11 .")["data"]["capio.control.token"].as<std::string>(), "");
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
    ControlService service;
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
    ControlService service;
    const ScopedControlService running(&service);
    network.incoming_file = R"({"ok":true})";
    const auto size       = " " + std::to_string(network.incoming_file.size());
    std::thread listener([&] {
        const auto message = network.message(0);
        ASSERT_TRUE(message.has_value());
        const auto id = request_number(message->first);
        remote_control_reply_handler(RemoteRequest("0021 " + id + size, "other"));
    });
    EXPECT_EQ(service.requests().execute("1 other"), network.incoming_file);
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
    ControlService service;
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

TEST(ControlServiceStartTest, MonitorsNeedAToken) {
    MonitoredBackend monitored;
    const ScopedTestBackend scoped(&monitored);
    EXPECT_THROW(ControlService(), std::runtime_error);
}

TEST(ControlServiceStartTest, ItListensInTheNetworkOfTheBackend) {
    NetworkBackend network;
    const ScopedTestBackend scoped(&network);
    EXPECT_THROW(ControlService(), std::runtime_error);               // no token
    const ScopedConfiguration config({"capio.control.token=secret"}); // the port has a default
    ControlService service;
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
    ControlService service;
    service.start(); // it needs no token
    EXPECT_LT(service.connect(), 0);
}

TEST(ControlServiceStartTest, APortThatIsTakenStopsOnlyTheService) {
    struct TakenPort : NetworkBackend {
        int listenService(unsigned int) override { return -1; }
    } network;
    const ScopedTestBackend scoped(&network);
    const ScopedConfiguration config({"capio.control.token=secret"});
    ControlService service;
    service.start();
    EXPECT_LT(service.connect(), 0);
}
