#include <gtest/gtest.h>

#include <stdexcept>

#include "remote/discovery.hpp"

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
