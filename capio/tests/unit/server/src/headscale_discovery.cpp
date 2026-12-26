#ifdef CAPIO_HAS_TAILNET
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

#include "connect_recording_backend.hpp"
#include "remote/discovery.hpp"
#include "utils/server_state.hpp"

namespace {

/// The status of a node that sees a server, a laptop with no tag, and a server that is offline
const char *const STATUS = R"({"Self":{"DNSName":"my-host-1.capio.internal."},"Peer":{
    "nodekey:a":{"HostName":"other","DNSName":"my-host-2.capio.internal.","Online":true,"Tags":["tag:capio"]},
    "nodekey:b":{"HostName":"laptop","DNSName":"laptop.capio.internal.","Online":true},
    "nodekey:c":{"HostName":"my-host-3","DNSName":"","Online":false,"Tags":["tag:capio"]},
    "nodekey:d":{"HostName":"capio-monitor-laptop","DNSName":"capio-monitor-laptop.capio.internal.","Online":true,"Tags":["tag:capio"]}}})";

/// A backend that sees the tailnet from the inside
class StatusBackend : public ConnectRecordingBackend {
    std::mutex lock;
    std::string answer = STATUS;

  public:
    std::atomic_int reads{0};

    std::string status() override {
        ++reads;
        const std::lock_guard guard(lock);
        if (answer.empty()) {
            throw std::runtime_error("the node does not answer");
        }
        return answer;
    }

    /// @param next The next status; empty: it cannot be read
    void become(std::string next) {
        const std::lock_guard guard(lock);
        answer = std::move(next);
    }
};

/// A discovery over a StatusBackend, which is the backend of the server meanwhile
struct Discovery {
    StatusBackend peers;
    HeadscaleDiscoveryInterface discovery;

    explicit Discovery(const std::string &tag) : discovery(tag) {
        backend = &peers;
        discovery.start("tailnet:my-host-1:7601", 50);
    }
    ~Discovery() {
        discovery.stop();
        backend = nullptr;
    }

    /// Waits until the status was read @p times more
    bool polls(const int times) {
        const int target = peers.reads + times;
        return waitFor([&] { return peers.reads >= target; });
    }

    template <typename Condition> static bool waitFor(Condition condition) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!condition() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return condition();
    }
};

} // namespace

TEST(HeadscaleDiscoveryTest, theLoginAddressIsInTheStatus) {
    EXPECT_EQ(tailnet_login_url(R"({"AuthURL":"https://hs/register/k?a=1\u0026b=2","Self":{}})"),
              "https://hs/register/k?a=1&b=2");
    EXPECT_EQ(tailnet_login_url(R"({"AuthURL":"","Self":{}})"), "");
    EXPECT_EQ(tailnet_login_url(STATUS), "");
    EXPECT_EQ(tailnet_login_url("not a status"), "");
}

TEST(HeadscaleDiscoveryTest, parsesTheStatusOfATailnetNode) {
    const auto peers = parse_tailnet_status(STATUS, "tag:capio");
    ASSERT_EQ(peers.size(), 2u);
    EXPECT_EQ(peers[0].name, "my-host-2");
    EXPECT_TRUE(peers[0].online);
    EXPECT_EQ(peers[1].name, "my-host-3"); // no DNSName
    EXPECT_FALSE(peers[1].online);
    EXPECT_EQ(parse_tailnet_status(STATUS, "").size(), 3u);
}

TEST(HeadscaleDiscoveryTest, aStatusWithMissingFieldsIsRead) {
    EXPECT_TRUE(parse_tailnet_status(R"({"Self":{},"Peer":null})", "").empty());
    EXPECT_TRUE(parse_tailnet_status(R"({"Self":{}})", "").empty());
    const auto peers = parse_tailnet_status(
        R"({"Self":{},"Peer":{"a":{},"b":"junk","c":{"HostName":"x","Online":"maybe"}}})", "");
    ASSERT_EQ(peers.size(), 1u);
    EXPECT_FALSE(peers[0].online);
    EXPECT_THROW(parse_tailnet_status("{}", ""), std::runtime_error);
    EXPECT_THROW(parse_tailnet_status("<html>502</html>", ""), std::runtime_error);
    EXPECT_THROW(parse_tailnet_status("{", ""), std::runtime_error);
}

TEST(HeadscaleDiscoveryTest, peerTokenKeepsProtocolAndPort) {
    EXPECT_EQ(headscale_peer_token("tailnet:capio-a:7600", "capio-b"), "tailnet:capio-b:7600");
    EXPECT_EQ(headscale_peer_token("garbage", "beta"), "");
    EXPECT_EQ(headscale_peer_token("tailnet:alpha:", "beta"), "");
}

/*
 * Nobody has to tag the machines: the backend finds out which ones run a server of the workflow.
 */
TEST(HeadscaleDiscoveryTest, withoutATagEveryNodeOnlineIsAsked) {
    testing::internal::CaptureStdout();
    {
        Discovery d("");
        EXPECT_TRUE(d.waitFor([&] { return d.peers.connectedTo("tailnet:laptop:7601"); }));
        EXPECT_TRUE(d.peers.connectedTo("tailnet:my-host-2:7601"));
        EXPECT_TRUE(d.polls(3));
        EXPECT_FALSE(d.peers.connectedTo("tailnet:my-host-3:7601"));
        EXPECT_FALSE(d.peers.connectedTo("tailnet:my-host-1:7601"));
    }
    const std::string output = testing::internal::GetCapturedStdout();
    const auto at            = output.find("Discovered node my-host-2");
    ASSERT_NE(at, std::string::npos) << output;
    EXPECT_EQ(output.find("Discovered node my-host-2", at + 1), std::string::npos)
        << "announced again at every poll";
}

TEST(HeadscaleDiscoveryTest, withATagOnlyItsNodesAreAsked) {
    Discovery d("tag:capio");
    EXPECT_TRUE(d.waitFor([&] { return d.peers.connectedTo("tailnet:my-host-2:7601"); }));
    EXPECT_TRUE(d.polls(3));
    EXPECT_FALSE(d.peers.connectedTo("tailnet:laptop:7601"));
}

TEST(HeadscaleDiscoveryTest, aNodeThatComesOnlineLaterIsDiscoveredThen) {
    Discovery d("");
    ASSERT_TRUE(d.polls(3));
    ASSERT_FALSE(d.peers.connectedTo("tailnet:my-host-3:7601"));
    d.peers.become(R"({"Self":{},"Peer":{"c":{"DNSName":"my-host-3.x.","Online":true}}})");
    EXPECT_TRUE(d.waitFor([&] { return d.peers.connectedTo("tailnet:my-host-3:7601"); }));
}

TEST(HeadscaleDiscoveryTest, aFailureIsReportedOnceAndTheDiscoveryGoesOn) {
    testing::internal::CaptureStdout();
    {
        Discovery d("");
        d.peers.become("");
        EXPECT_TRUE(d.polls(4));
        d.peers.become(R"({"Self":{},"Peer":{"d":{"DNSName":"late.x.","Online":true}}})");
        EXPECT_TRUE(d.waitFor([&] { return d.peers.connectedTo("tailnet:late:7601"); }));
    }
    const std::string output = testing::internal::GetCapturedStdout();
    const auto first         = output.find("Headscale discovery failed: the node does not answer");
    ASSERT_NE(first, std::string::npos) << output;
    EXPECT_EQ(output.find("Headscale discovery failed", first + 1), std::string::npos);
}

TEST(HeadscaleDiscoveryTest, anotherBackendIsAnError) {
    ConnectRecordingBackend peers;
    backend = &peers;
    HeadscaleDiscoveryInterface discovery("");
    EXPECT_THROW(discovery.start("tailnet:my-host-1:7601", 50), std::runtime_error);
    backend = nullptr;
}

#endif // CAPIO_HAS_TAILNET
