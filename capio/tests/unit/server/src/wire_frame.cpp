#include <gtest/gtest.h>

#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "remote/wire_frame.hpp"

TEST(WireFrameTest, roundTripsARequestAndFilePayload) {
    const std::string request = "0002 4";
    const char file[]         = {'D', 'A', 'T', 'A'};
    const auto bytes = WireFrame::encode(WireFrame::Type::request_with_file, request.data(),
                                         request.size(), file, sizeof(file));

    ASSERT_EQ(bytes.size(), WireFrame::header_size + request.size() + sizeof(file));
    EXPECT_TRUE(WireFrame::validate(bytes).has_value());
    const auto header = WireFrame::read_header(bytes.data(), bytes.size());
    ASSERT_TRUE(header.has_value());
    EXPECT_EQ(header->type, static_cast<unsigned char>(WireFrame::Type::request_with_file));
    EXPECT_EQ(header->request_size, request.size());
    EXPECT_EQ(header->file_size, sizeof(file));
    EXPECT_EQ(bytes[WireFrame::header_size - 1], sizeof(file));

    const auto decoded = WireFrame::decode(bytes);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->type(), header->type);
    EXPECT_EQ(decoded->request(), request);
    ASSERT_EQ(decoded->file_size(), sizeof(file));
    EXPECT_EQ(std::string(reinterpret_cast<const char *>(decoded->file_data()), sizeof(file)),
              "DATA");
}

TEST(WireFrameTest, supportsRequestOnlyHelloAndHeartbeatFrames) {
    const std::string request = "0001 ping";
    const auto request_bytes =
        WireFrame::encode(WireFrame::Type::request, request.data(), request.size(), nullptr, 0);
    const auto request_frame = WireFrame::decode(request_bytes);
    ASSERT_TRUE(request_frame.has_value());
    EXPECT_EQ(request_frame->file_size(), 0);
    EXPECT_EQ(request_frame->request(), request);

    const std::string hello = std::string("node-a") + '\0' + "workflow";
    const auto hello_bytes =
        WireFrame::encode(WireFrame::Type::hello, hello.data(), hello.size(), nullptr, 0);
    const auto hello_frame = WireFrame::decode(hello_bytes);
    ASSERT_TRUE(hello_frame.has_value());
    EXPECT_EQ(hello_frame->request(), hello);

    const auto heartbeat_bytes =
        WireFrame::encode(WireFrame::Type::heartbeat, nullptr, 0, nullptr, 0);
    const auto heartbeat = WireFrame::decode(heartbeat_bytes);
    ASSERT_TRUE(heartbeat.has_value());
    EXPECT_EQ(heartbeat->type(), static_cast<unsigned char>(WireFrame::Type::heartbeat));
    EXPECT_EQ(heartbeat->request(), "");
    EXPECT_EQ(heartbeat->file_size(), 0);
}

TEST(WireFrameTest, rejectsIncompleteAndInconsistentFrames) {
    EXPECT_FALSE(WireFrame::read_header(nullptr, 0).has_value());
    const std::vector<unsigned char> short_frame(WireFrame::header_size - 1, 0);
    EXPECT_FALSE(WireFrame::validate(short_frame).has_value());
    EXPECT_FALSE(WireFrame::decode(short_frame).has_value());

    const std::string request = "0001 x";
    auto bytes =
        WireFrame::encode(WireFrame::Type::request, request.data(), request.size(), nullptr, 0);
    bytes[8] = static_cast<unsigned char>(request.size() + 1); // declare too many request bytes
    EXPECT_FALSE(WireFrame::validate(bytes).has_value());
    EXPECT_FALSE(WireFrame::decode(bytes).has_value());

    bytes = WireFrame::encode(WireFrame::Type::request_with_file, request.data(), request.size(),
                              "x", 1);
    bytes.pop_back(); // the header still declares the file byte
    EXPECT_FALSE(WireFrame::decode(bytes).has_value());
}

TEST(WireFrameTest, rejectsInvalidEncodingArguments) {
    const char byte = 'x';
    EXPECT_THROW((void) WireFrame::encode(WireFrame::Type::request, nullptr, 1, nullptr, 0),
                 std::invalid_argument);
    EXPECT_THROW((void) WireFrame::encode(WireFrame::Type::request_with_file, &byte, 1, nullptr, 1),
                 std::invalid_argument);
    EXPECT_THROW((void) WireFrame::encode(WireFrame::Type::request_with_file, &byte, 1, &byte,
                                          std::numeric_limits<size_t>::max()),
                 std::invalid_argument);
    EXPECT_THROW((void) WireFrame::encode(WireFrame::Type::request, &byte,
                                          std::numeric_limits<size_t>::max(), nullptr, 0),
                 std::invalid_argument);
    EXPECT_THROW((void) WireFrame::encode(
                     WireFrame::Type::request_with_file, &byte,
                     std::numeric_limits<size_t>::max() - WireFrame::header_size, &byte, 1),
                 std::invalid_argument);
}
