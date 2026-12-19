#ifdef CAPIO_HAS_TAILNET
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <netinet/in.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

#include "connect_recording_backend.hpp"
#include "remote/discovery.hpp"
#include "remote/tailnet_status.hpp"

extern Backend *backend;

namespace {
// Shape of the answer of GET /api/v1/node (protobuf JSON mapping, camelCase fields)
const char *const NODE_LIST = R"({"nodes":[
  {"id":"1","name":"alpha","givenName":"alpha","online":true,"tags":["tag:capio"]},
  {"id":"2","name":"beta","givenName":"beta","online":false,"tags":["tag:capio","tag:other"]},
  {"id":"3","name":"laptop","givenName":"laptop","online":true,"tags":[]},
  {"id":"4","name":"gamma","online":true,"tags":["tag:capio"]},
  {"id":"5","name":"srv","givenName":"srv","online":true,"tags":["tag:other"]}
]})";
} // namespace

TEST(HeadscaleDiscoveryTest, parseKeepsOnlyNodesWithTheTag) {
    const auto peers = parse_headscale_nodes(NODE_LIST, "tag:capio");
    ASSERT_EQ(peers.size(), 3u);
    EXPECT_EQ(peers[0].name, "alpha");
    EXPECT_TRUE(peers[0].online);
    EXPECT_EQ(peers[1].name, "beta");
    EXPECT_FALSE(peers[1].online);
    EXPECT_EQ(peers[1].tags.size(), 2u);
    // No givenName: the name is used
    EXPECT_EQ(peers[2].name, "gamma");
}

TEST(HeadscaleDiscoveryTest, emptyTagAcceptsEveryNode) {
    EXPECT_EQ(parse_headscale_nodes(NODE_LIST, "").size(), 5u);
}

// Headscale omits the fields that are empty: a node without them must not break the whole list
TEST(HeadscaleDiscoveryTest, aNodeWithMissingFieldsIsSkippedOrOffline) {
    const auto peers = parse_headscale_nodes(
        R"({"nodes":[{"id":"1"},{"name":"x","tags":["tag:capio"]},)"
        R"({"givenName":"","name":"y","online":true,"tags":["tag:capio"]},)"
        R"({"givenName":["z"],"tags":["tag:capio"]},"junk",)"
        R"({"name":"w","online":"maybe","tags":["tag:capio",3]},{"name":"untagged"}]})",
        "tag:capio");
    ASSERT_EQ(peers.size(), 3u);
    EXPECT_EQ(peers[0].name, "x");
    EXPECT_FALSE(peers[0].online);
    EXPECT_EQ(peers[1].name, "y");
    EXPECT_TRUE(peers[1].online);
    EXPECT_EQ(peers[2].name, "w");
    EXPECT_FALSE(peers[2].online);
}

TEST(HeadscaleDiscoveryTest, emptyListIsNotAnError) {
    // protobuf JSON omits empty lists
    EXPECT_TRUE(parse_headscale_nodes("{}", "tag:capio").empty());
    EXPECT_TRUE(parse_headscale_nodes(R"({"nodes":[]})", "tag:capio").empty());
}

TEST(HeadscaleDiscoveryTest, malformedAnswerThrows) {
    EXPECT_THROW(parse_headscale_nodes("<html>502</html>", ""), std::runtime_error);
    EXPECT_THROW(parse_headscale_nodes(R"({"nodes":3})", ""), std::runtime_error);
    EXPECT_THROW(parse_headscale_nodes(R"({"message":"unauthorized"})", ""), std::runtime_error);
}

TEST(HeadscaleDiscoveryTest, peerTokenKeepsProtocolAndPort) {
    EXPECT_EQ(headscale_peer_token("tailnet:capio-a:7600", "capio-b"), "tailnet:capio-b:7600");
    EXPECT_EQ(headscale_peer_token("garbage", "beta"), "");
    EXPECT_EQ(headscale_peer_token("tailnet:alpha:", "beta"), "");
}

TEST(HeadscaleDiscoveryTest, anApiKeyNeedsTheUrl) {
    EXPECT_THROW(HeadscaleDiscoveryInterface("", "key", "tag:capio"), std::runtime_error);
    EXPECT_NO_THROW(HeadscaleDiscoveryInterface("", "", "tag:capio"));
}

namespace {
// Answer of a real Headscale v0.29.8: two nodes tagged tag:capio (with ordinary host names) and a
// personal laptop
const char *const REAL_HEADSCALE_ANSWER =
    R"JSON({"nodes":[{"id":"2","ipAddresses":["100.64.0.2","fd7a:115c:a1e0::2"],"name":"laptop","user":{"id":"1","name":"capio","createdAt":"2026-12-11T20:58:52.375541008Z","displayName":"","email":"","providerId":"","provider":"","profilePicUrl":""},"givenName":"laptop","online":true,"tags":[]},{"id":"1","ipAddresses":["100.64.0.1","fd7a:115c:a1e0::1"],"name":"my-host-1","user":{"id":"2147455555","name":"tagged-devices","createdAt":"0001-01-01T00:00:00Z","displayName":"Tagged Devices","email":"","providerId":"","provider":"","profilePicUrl":""},"givenName":"my-host-1","online":true,"tags":["tag:capio"]},{"id":"3","ipAddresses":["100.64.0.3","fd7a:115c:a1e0::3"],"name":"my-host-2","user":{"id":"2147455555","name":"tagged-devices","createdAt":"0001-01-01T00:00:00Z","displayName":"Tagged Devices","email":"","providerId":"","provider":"","profilePicUrl":""},"givenName":"my-host-2","online":true,"tags":["tag:capio"]}]})JSON";
} // namespace

TEST(HeadscaleDiscoveryTest, parsesTheAnswerOfARealHeadscale) {
    const auto peers = parse_headscale_nodes(REAL_HEADSCALE_ANSWER, "tag:capio");
    ASSERT_EQ(peers.size(), 2u);
    EXPECT_EQ(peers[0].name, "my-host-1");
    EXPECT_TRUE(peers[0].online);
    EXPECT_EQ(peers[1].name, "my-host-2");
    // The personal laptop is not a CAPIO server
    EXPECT_EQ(parse_headscale_nodes(REAL_HEADSCALE_ANSWER, "").size(), 3u);
}

namespace {

/// A minimal Headscale REST gateway: GET /api/v1/node with a Bearer key
class FakeHeadscale {
    int listener = -1;
    std::atomic_bool stopping{false};
    std::thread thread;
    std::mutex lock;
    std::string body;

  public:
    std::atomic_int requests{0};
    std::atomic_int unauthorized{0};
    std::string url;

    FakeHeadscale(std::string answer, const std::string &valid_key) : body(std::move(answer)) {
        listener = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family      = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address));
        listen(listener, 8);
        socklen_t length = sizeof(address);
        getsockname(listener, reinterpret_cast<sockaddr *>(&address), &length);
        url = "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port)) + "/";
        timeval timeout{0, 100000};
        setsockopt(listener, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

        thread = std::thread([this, valid_key] {
            while (!stopping) {
                const int client = accept(listener, nullptr, nullptr);
                if (client < 0) {
                    continue;
                }
                char buffer[4096]  = {0};
                const ssize_t size = recv(client, buffer, sizeof(buffer) - 1, 0);
                const std::string request(buffer, size > 0 ? static_cast<size_t>(size) : 0);
                ++requests;
                std::string answer;
                if (request.rfind("GET /api/v1/node ", 0) == 0 &&
                    request.find("Authorization: Bearer " + valid_key + "\r\n") !=
                        std::string::npos) {
                    const std::lock_guard guard(lock);
                    answer =
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                        std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
                } else {
                    ++unauthorized;
                    answer = "HTTP/1.1 401 Unauthorized\r\nContent-Length: 12\r\n"
                             "Connection: close\r\n\r\nUnauthorized";
                }
                [[maybe_unused]] const auto r = send(client, answer.data(), answer.size(), 0);
                close(client);
            }
        });
    }

    ~FakeHeadscale() {
        stopping = true;
        thread.join();
        close(listener);
    }

    void answer(std::string new_body) {
        const std::lock_guard guard(lock);
        body = std::move(new_body);
    }
};

template <typename Condition> bool wait_for(Condition condition, int seconds = 10) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (!condition() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return condition();
}

constexpr const char *OWN_TOKEN = "tailnet:my-host-1:7601";

} // namespace

/*
 * The whole path of the discovery: HTTP request with the key, the answer of a real Headscale,
 * the filter on the name, and connect_to() of the online peers other than this server.
 */
TEST(HeadscaleDiscoveryTest, connectsToTheOnlineCapioPeersOnly) {
    FakeHeadscale headscale(REAL_HEADSCALE_ANSWER, "secret-key");
    ConnectRecordingBackend peers;
    ASSERT_EQ(backend, nullptr);
    backend = &peers;
    {
        HeadscaleDiscoveryInterface discovery(headscale.url, "secret-key", "tag:capio");
        testing::internal::CaptureStdout();
        discovery.start(OWN_TOKEN, 100);
        const bool found = wait_for([&] { return peers.connectedTo("tailnet:my-host-2:7601"); });
        discovery.stop();
        const std::string output = testing::internal::GetCapturedStdout();

        EXPECT_TRUE(found);
        EXPECT_FALSE(peers.connectedTo("tailnet:my-host-1:7601"))
            << "a server must not dial itself";
        EXPECT_FALSE(peers.connectedTo("tailnet:laptop:7601"));
        // Yellow line, once, when the server is discovered
        const std::string yellow = "\033[1;33m";
        const auto at            = output.find("Discovered server my-host-2");
        ASSERT_NE(at, std::string::npos) << output;
        EXPECT_NE(output.rfind(yellow, at), std::string::npos);
        EXPECT_EQ(output.find("Discovered server my-host-2", at + 1), std::string::npos)
            << "announced again at every poll";
        EXPECT_EQ(output.find("secret-key"), std::string::npos) << "the key was printed";
    }
    backend = nullptr;
}

TEST(HeadscaleDiscoveryTest, aWrongApiKeyConnectsToNobodyAndDoesNotFlood) {
    FakeHeadscale headscale(REAL_HEADSCALE_ANSWER, "secret-key");
    ConnectRecordingBackend peers;
    ASSERT_EQ(backend, nullptr);
    backend = &peers;
    {
        HeadscaleDiscoveryInterface discovery(headscale.url, "wrong-key", "tag:capio");
        testing::internal::CaptureStdout();
        discovery.start(OWN_TOKEN, 50);
        ASSERT_TRUE(wait_for([&] { return headscale.unauthorized >= 4; }));
        discovery.stop();
        const std::string output = testing::internal::GetCapturedStdout();

        EXPECT_FALSE(peers.connectedTo("tailnet:my-host-2:7601"));
        // The failure is reported once per outage, and never with the key
        const auto first = output.find("Headscale discovery failed");
        ASSERT_NE(first, std::string::npos) << output;
        EXPECT_NE(output.find("HTTP 401"), std::string::npos);
        EXPECT_EQ(output.find("Headscale discovery failed", first + 1), std::string::npos);
        EXPECT_EQ(output.find("wrong-key"), std::string::npos);
    }
    backend = nullptr;
}

TEST(HeadscaleDiscoveryTest, aNodeThatComesOnlineLaterIsDiscoveredThen) {
    // my-host-2 is registered but offline
    std::string offline = REAL_HEADSCALE_ANSWER;
    const auto marker   = offline.find("\"givenName\":\"my-host-2\",\"online\":true");
    ASSERT_NE(marker, std::string::npos);
    offline.replace(marker, std::string("\"givenName\":\"my-host-2\",\"online\":true").size(),
                    "\"givenName\":\"my-host-2\",\"online\":false");

    FakeHeadscale headscale(offline, "k");
    ConnectRecordingBackend peers;
    ASSERT_EQ(backend, nullptr);
    backend = &peers;
    {
        HeadscaleDiscoveryInterface discovery(headscale.url, "k", "tag:capio");
        discovery.start(OWN_TOKEN, 50);
        ASSERT_TRUE(wait_for([&] { return headscale.requests >= 3; }));
        EXPECT_FALSE(peers.connectedTo("tailnet:my-host-2:7601"));

        headscale.answer(REAL_HEADSCALE_ANSWER);
        EXPECT_TRUE(wait_for([&] { return peers.connectedTo("tailnet:my-host-2:7601"); }));
        discovery.stop();
    }
    backend = nullptr;
}

TEST(HeadscaleDiscoveryTest, anUnreachableHeadscaleDoesNotStopTheServer) {
    ConnectRecordingBackend peers;
    ASSERT_EQ(backend, nullptr);
    backend = &peers;
    {
        // Nothing listens on port 1
        HeadscaleDiscoveryInterface discovery("http://127.0.0.1:1", "k", "tag:capio");
        discovery.start(OWN_TOKEN, 50);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        discovery.stop(); // returns, the thread did not die or hang
    }
    backend = nullptr;
}

namespace {
/// A backend that sees the tailnet from the inside
class StatusBackend : public ConnectRecordingBackend, public TailnetStatusSource {
  public:
    std::string tailnet_status() override {
        return R"({"Self":{"DNSName":"my-host-1.capio.internal."},"Peer":{
            "nodekey:a":{"HostName":"other","DNSName":"my-host-2.capio.internal.","Online":true,"Tags":["tag:capio"]},
            "nodekey:b":{"HostName":"laptop","DNSName":"laptop.capio.internal.","Online":true},
            "nodekey:c":{"HostName":"my-host-3","DNSName":"","Online":false,"Tags":["tag:capio"]}}})";
    }
};
} // namespace

TEST(HeadscaleDiscoveryTest, parsesTheStatusOfATailnetNode) {
    const auto peers = parse_tailnet_status(StatusBackend().tailnet_status(), "tag:capio");
    ASSERT_EQ(peers.size(), 2u);
    EXPECT_EQ(peers[0].name, "my-host-2");
    EXPECT_TRUE(peers[0].online);
    EXPECT_EQ(peers[1].name, "my-host-3");
    EXPECT_FALSE(peers[1].online);
    EXPECT_TRUE(parse_tailnet_status(R"({"Self":{},"Peer":null})", "").empty());
    EXPECT_THROW(parse_tailnet_status("{}", ""), std::runtime_error);
}

TEST(HeadscaleDiscoveryTest, withoutAnApiKeyTheBackendListsTheNodes) {
    StatusBackend peers;
    ASSERT_EQ(backend, nullptr);
    backend = &peers;
    {
        HeadscaleDiscoveryInterface discovery("", "", "tag:capio");
        discovery.start(OWN_TOKEN, 50);
        EXPECT_TRUE(wait_for([&] { return peers.connectedTo("tailnet:my-host-2:7601"); }));
        discovery.stop();
    }
    EXPECT_FALSE(peers.connectedTo("tailnet:laptop:7601"));
    backend = nullptr;
}

TEST(HeadscaleDiscoveryTest, withoutAnApiKeyAnotherBackendIsAnError) {
    ConnectRecordingBackend peers;
    ASSERT_EQ(backend, nullptr);
    backend = &peers;
    HeadscaleDiscoveryInterface discovery("", "", "tag:capio");
    EXPECT_THROW(discovery.start(OWN_TOKEN, 50), std::runtime_error);
    backend = nullptr;
}

TEST(HeadscaleDiscoveryTest, theTagOfThisNodeIsReadFromTheStatus) {
    EXPECT_TRUE(
        tailnet_status_has_tag(R"({"Self":{"Tags":["tag:a","tag:wf"]},"Peer":null})", "tag:wf"));
    EXPECT_FALSE(tailnet_status_has_tag(R"({"Self":{"Tags":["tag:a"]}})", "tag:wf"));
    // A node without tags has none in its status, or null
    EXPECT_FALSE(tailnet_status_has_tag(R"({"Self":{"Tags":null}})", "tag:wf"));
    EXPECT_FALSE(tailnet_status_has_tag(R"({"Self":{}})", "tag:wf"));
    EXPECT_THROW(tailnet_status_has_tag("{}", "tag:wf"), std::runtime_error);
    EXPECT_THROW(tailnet_status_has_tag("{not json", "tag:wf"), std::runtime_error);
}

#endif // CAPIO_HAS_TAILNET
