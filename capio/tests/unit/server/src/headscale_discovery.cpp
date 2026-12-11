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

extern Backend *backend;

namespace {
// Shape of the answer of GET /api/v1/node (protobuf JSON mapping, camelCase fields)
const char *const NODE_LIST = R"({"nodes":[
  {"id":"1","name":"capio-a","givenName":"capio-a","online":true},
  {"id":"2","name":"capio-b","givenName":"capio-b","online":false},
  {"id":"3","name":"laptop","givenName":"laptop","online":true},
  {"id":"4","name":"capio-c","online":true}
]})";
} // namespace

TEST(HeadscaleDiscoveryTest, parseKeepsOnlyNodesWithThePrefix) {
    const auto peers = parse_headscale_nodes(NODE_LIST, "capio-");
    ASSERT_EQ(peers.size(), 3u);
    EXPECT_EQ(peers[0].name, "capio-a");
    EXPECT_TRUE(peers[0].online);
    EXPECT_EQ(peers[1].name, "capio-b");
    EXPECT_FALSE(peers[1].online);
    // No givenName: the name is used
    EXPECT_EQ(peers[2].name, "capio-c");
}

TEST(HeadscaleDiscoveryTest, emptyPrefixAcceptsEveryNode) {
    EXPECT_EQ(parse_headscale_nodes(NODE_LIST, "").size(), 4u);
}

// Headscale omits the fields that are empty: a node without them must not break the whole list
TEST(HeadscaleDiscoveryTest, aNodeWithMissingFieldsIsSkippedOrOffline) {
    const auto peers = parse_headscale_nodes(
        R"({"nodes":[{"id":"1"},{"name":"capio-x"},{"givenName":"","name":"capio-y","online":true},)"
        R"({"givenName":["capio-z"]},"junk",{"name":"capio-w","online":"maybe"}]})",
        "capio-");
    ASSERT_EQ(peers.size(), 3u);
    EXPECT_EQ(peers[0].name, "capio-x");
    EXPECT_FALSE(peers[0].online);
    EXPECT_EQ(peers[1].name, "capio-y");
    EXPECT_TRUE(peers[1].online);
    EXPECT_EQ(peers[2].name, "capio-w");
    EXPECT_FALSE(peers[2].online);
}

TEST(HeadscaleDiscoveryTest, emptyListIsNotAnError) {
    // protobuf JSON omits empty lists
    EXPECT_TRUE(parse_headscale_nodes("{}", "capio-").empty());
    EXPECT_TRUE(parse_headscale_nodes(R"({"nodes":[]})", "capio-").empty());
}

TEST(HeadscaleDiscoveryTest, malformedAnswerThrows) {
    EXPECT_THROW(parse_headscale_nodes("<html>502</html>", ""), std::runtime_error);
    EXPECT_THROW(parse_headscale_nodes(R"({"nodes":3})", ""), std::runtime_error);
    EXPECT_THROW(parse_headscale_nodes(R"({"message":"unauthorized"})", ""), std::runtime_error);
}

TEST(HeadscaleDiscoveryTest, peerTokenKeepsProtocolAndPort) {
    EXPECT_EQ(headscale_peer_token("tailnet:capio-a:7600", "capio-b"), "tailnet:capio-b:7600");
    EXPECT_EQ(headscale_peer_token("garbage", "capio-b"), "");
    EXPECT_EQ(headscale_peer_token("tailnet:capio-a:", "capio-b"), "");
}

TEST(HeadscaleDiscoveryTest, needsUrlAndApiKey) {
    EXPECT_THROW(HeadscaleDiscoveryInterface("", "key", "capio-"), std::runtime_error);
    EXPECT_THROW(HeadscaleDiscoveryInterface("https://hs.example.org", "", "capio-"),
                 std::runtime_error);
}

namespace {
// Answer of a real Headscale v0.29.8 with two tagged CAPIO nodes and a personal laptop
const char *const REAL_HEADSCALE_ANSWER = R"JSON({"nodes":[{"id":"1","ipAddresses":["100.64.0.1","fd7a:115c:a1e0::1"],"name":"capio-a","user":{"id":"2147455555","name":"tagged-devices","createdAt":"0001-01-01T00:00:00Z","displayName":"Tagged Devices","email":"","providerId":"","provider":"","profilePicUrl":""},"givenName":"capio-a","online":true},{"id":"2","ipAddresses":["100.64.0.2","fd7a:115c:a1e0::2"],"name":"capio-b","user":{"id":"2147455555","name":"tagged-devices","createdAt":"0001-01-01T00:00:00Z","displayName":"Tagged Devices","email":"","providerId":"","provider":"","profilePicUrl":""},"givenName":"capio-b","online":true},{"id":"3","ipAddresses":["100.64.0.3","fd7a:115c:a1e0::3"],"name":"laptop","user":{"id":"1","name":"capio","createdAt":"2026-12-11T19:38:04.797511155Z","displayName":"","email":"","providerId":"","provider":"","profilePicUrl":""},"givenName":"laptop","online":true}]})JSON";
}

TEST(HeadscaleDiscoveryTest, parsesTheAnswerOfARealHeadscale) {
    const auto peers = parse_headscale_nodes(REAL_HEADSCALE_ANSWER, "capio-");
    ASSERT_EQ(peers.size(), 2u);
    EXPECT_EQ(peers[0].name, "capio-a");
    EXPECT_TRUE(peers[0].online);
    EXPECT_EQ(peers[1].name, "capio-b");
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
                char buffer[4096] = {0};
                const ssize_t size = recv(client, buffer, sizeof(buffer) - 1, 0);
                const std::string request(buffer, size > 0 ? static_cast<size_t>(size) : 0);
                ++requests;
                std::string answer;
                if (request.rfind("GET /api/v1/node ", 0) == 0 &&
                    request.find("Authorization: Bearer " + valid_key + "\r\n") !=
                        std::string::npos) {
                    const std::lock_guard guard(lock);
                    answer = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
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

constexpr const char *OWN_TOKEN = "tailnet:capio-a:7601";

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
        HeadscaleDiscoveryInterface discovery(headscale.url, "secret-key", "capio-");
        testing::internal::CaptureStdout();
        discovery.start(OWN_TOKEN, 100);
        const bool found = wait_for([&] { return peers.connectedTo("tailnet:capio-b:7601"); });
        discovery.stop();
        const std::string output = testing::internal::GetCapturedStdout();

        EXPECT_TRUE(found);
        EXPECT_FALSE(peers.connectedTo("tailnet:capio-a:7601")) << "a server must not dial itself";
        EXPECT_FALSE(peers.connectedTo("tailnet:laptop:7601"));
        // Yellow line, once, when the server is discovered
        const std::string yellow = "\033[1;33m";
        const auto at            = output.find("Discovered server capio-b");
        ASSERT_NE(at, std::string::npos) << output;
        EXPECT_NE(output.rfind(yellow, at), std::string::npos);
        EXPECT_EQ(output.find("Discovered server capio-b", at + 1), std::string::npos)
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
        HeadscaleDiscoveryInterface discovery(headscale.url, "wrong-key", "capio-");
        testing::internal::CaptureStdout();
        discovery.start(OWN_TOKEN, 50);
        ASSERT_TRUE(wait_for([&] { return headscale.unauthorized >= 4; }));
        discovery.stop();
        const std::string output = testing::internal::GetCapturedStdout();

        EXPECT_FALSE(peers.connectedTo("tailnet:capio-b:7601"));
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
    // capio-b is registered but offline
    std::string offline = REAL_HEADSCALE_ANSWER;
    const auto marker   = offline.find("\"givenName\":\"capio-b\",\"online\":true");
    ASSERT_NE(marker, std::string::npos);
    offline.replace(marker, std::string("\"givenName\":\"capio-b\",\"online\":true").size(),
                    "\"givenName\":\"capio-b\",\"online\":false");

    FakeHeadscale headscale(offline, "k");
    ConnectRecordingBackend peers;
    ASSERT_EQ(backend, nullptr);
    backend = &peers;
    {
        HeadscaleDiscoveryInterface discovery(headscale.url, "k", "capio-");
        discovery.start(OWN_TOKEN, 50);
        ASSERT_TRUE(wait_for([&] { return headscale.requests >= 3; }));
        EXPECT_FALSE(peers.connectedTo("tailnet:capio-b:7601"));

        headscale.answer(REAL_HEADSCALE_ANSWER);
        EXPECT_TRUE(wait_for([&] { return peers.connectedTo("tailnet:capio-b:7601"); }));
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
        HeadscaleDiscoveryInterface discovery("http://127.0.0.1:1", "k", "capio-");
        discovery.start(OWN_TOKEN, 50);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        discovery.stop(); // returns, the thread did not die or hang
    }
    backend = nullptr;
}
