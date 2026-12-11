#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "remote/backend/tailnet.hpp"

namespace {

/// The tailnet of the tests: servers reach each other through socketpairs
class FakeTailnet {
  public:
    struct Node {
        int listener_read  = -1;
        int listener_write = -1;
        std::deque<int> incoming;
    };
    std::mutex lock;
    std::map<std::string, Node> nodes;
};

class FakeTransport : public TailnetTransport {
    FakeTailnet &network;
    const std::string host;

  public:
    FakeTransport(FakeTailnet &network_, std::string host_)
        : network(network_), host(std::move(host_)) {}

    int listen(unsigned int) override {
        int pipe_fds[2];
        if (pipe(pipe_fds) != 0) {
            return -1;
        }
        const std::lock_guard guard(network.lock);
        network.nodes[host].listener_read  = pipe_fds[0];
        network.nodes[host].listener_write = pipe_fds[1];
        return pipe_fds[0];
    }

    int accept(int listener) override {
        char byte;
        if (read(listener, &byte, 1) != 1) {
            return -1;
        }
        const std::lock_guard guard(network.lock);
        auto &incoming = network.nodes[host].incoming;
        const int fd   = incoming.front();
        incoming.pop_front();
        return fd;
    }

    int dial(const std::string &target, unsigned int) override {
        int pair[2];
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
            return -1;
        }
        const std::lock_guard guard(network.lock);
        const auto node = network.nodes.find(target);
        if (node == network.nodes.end()) {
            close(pair[0]);
            close(pair[1]);
            return -1;
        }
        node->second.incoming.push_back(pair[1]);
        [[maybe_unused]] const auto r = write(node->second.listener_write, "x", 1);
        return pair[0];
    }
};

/// Both servers of a test run on this node: give them different names
class NamedTailnetBackend : public TailnetBackend {
  public:
    NamedTailnetBackend(FakeTailnet &network, const std::string &name)
        : TailnetBackend(std::make_unique<FakeTransport>(network, name), name, 7601) {
        node_name = name;
    }
};

/// What a server received. Its listening thread must be the one that calls recv_file().
struct Received {
    std::string source;
    int code;
    std::string content;
    std::vector<char> file;
};

/// Runs read_next_request() of a backend; a request "0002 <n>" carries a file of n bytes
class Pump {
    TailnetBackend &backend;
    std::mutex lock;
    std::condition_variable arrived;
    std::deque<Received> received;
    std::thread thread;

  public:
    explicit Pump(TailnetBackend &backend_) : backend(backend_) {
        thread = std::thread([this] {
            while (true) {
                const auto request = backend.read_next_request();
                if (request.get_source().empty()) {
                    return;
                }
                Received item{request.get_source(), request.get_code(), request.get_content(), {}};
                if (item.code == 2) {
                    item.file.resize(std::stoul(item.content));
                    backend.recv_file(item.file.data(), static_cast<long>(item.file.size()),
                                      item.source);
                }
                const std::lock_guard guard(lock);
                received.push_back(std::move(item));
                arrived.notify_all();
            }
        });
    }

    ~Pump() {
        backend.shutdown();
        thread.join();
    }

    bool next(Received &out) {
        std::unique_lock guard(lock);
        if (!arrived.wait_for(guard, std::chrono::seconds(20), [&] { return !received.empty(); })) {
            return false;
        }
        out = std::move(received.front());
        received.pop_front();
        return true;
    }
};

bool connect_and_wait(TailnetBackend &dialer, const std::string &token, const std::string &peer) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    dialer.connect_to(token);
    while (dialer.get_nodes().count(peer) == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return dialer.get_nodes().count(peer) != 0;
}

} // namespace

TEST(TailnetBackendTest, requestsGoInBothDirections) {
    FakeTailnet network;
    NamedTailnetBackend a(network, "capio-a"), b(network, "capio-b");
    Pump pump_a(a), pump_b(b);
    ASSERT_TRUE(connect_and_wait(a, "tailnet:capio-b:7601", "capio-b"));

    const std::string to_b = "0007 hello b";
    a.send_request(to_b.data(), static_cast<int>(to_b.size()), "capio-b");
    const std::string to_a = "0009 hello a";
    // b learns the name of a from its hello, which can arrive after a's own
    Received got;
    ASSERT_TRUE(pump_b.next(got));
    EXPECT_EQ(got.source, "capio-a");
    EXPECT_EQ(got.code, 7);
    EXPECT_EQ(got.content, "hello b");

    b.send_request(to_a.data(), static_cast<int>(to_a.size()), "capio-a");
    ASSERT_TRUE(pump_a.next(got));
    EXPECT_EQ(got.source, "capio-b");
    EXPECT_EQ(got.code, 9);
}

/*
 * Two servers send each other frames far larger than the socket buffers at the same time. A
 * transport that blocks while sending would leave each one waiting for the other to read.
 */
TEST(TailnetBackendTest, simultaneousLargeFilesDoNotDeadlock) {
    constexpr size_t SIZE = 64UL * 1024 * 1024;
    FakeTailnet network;
    NamedTailnetBackend a(network, "capio-a"), b(network, "capio-b");
    Pump pump_a(a), pump_b(b);
    ASSERT_TRUE(connect_and_wait(a, "tailnet:capio-b:7601", "capio-b"));

    std::vector<char> from_a(SIZE, 'a'), from_b(SIZE, 'b');
    const std::string request = "0002 " + std::to_string(SIZE);
    std::thread send_a([&] {
        a.send_file(request.data(), static_cast<int>(request.size()), from_a.data(),
                    static_cast<long>(SIZE), "capio-b");
    });
    std::thread send_b([&] {
        b.send_file(request.data(), static_cast<int>(request.size()), from_b.data(),
                    static_cast<long>(SIZE), "capio-a");
    });
    send_a.join();
    send_b.join();

    Received at_a, at_b;
    ASSERT_TRUE(pump_a.next(at_a));
    ASSERT_TRUE(pump_b.next(at_b));
    EXPECT_EQ(at_a.file, from_b);
    EXPECT_EQ(at_b.file, from_a);
}

TEST(TailnetBackendTest, onlyTheSmallerNameDials) {
    FakeTailnet network;
    NamedTailnetBackend a(network, "capio-a"), b(network, "capio-b");
    Pump pump_a(a), pump_b(b);

    // b is the larger name: it waits for a to dial
    b.connect_to("tailnet:capio-a:7601");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_EQ(b.get_nodes().size(), 1u);

    // Malformed tokens and unknown hosts are ignored
    a.connect_to("garbage");
    a.connect_to("tailnet:capio-b:notaport");
    a.connect_to("tailnet:capio-unknown:7601");
    EXPECT_EQ(a.get_nodes().size(), 1u);

    EXPECT_TRUE(connect_and_wait(a, "tailnet:capio-b:7601", "capio-b"));
    // Discovery calls again at every poll: no second connection
    a.connect_to("tailnet:capio-b:7601");
    EXPECT_EQ(a.get_nodes().size(), 2u);
}

TEST(TailnetBackendTest, sendingToAnUnknownPeerIsIgnoredAndBadArgumentsThrow) {
    FakeTailnet network;
    NamedTailnetBackend a(network, "capio-a");
    const std::string request = "0001 x";
    EXPECT_NO_THROW(a.send_request(request.data(), static_cast<int>(request.size()), "nobody"));
    EXPECT_THROW(a.send_request(nullptr, 5, "nobody"), std::invalid_argument);
    EXPECT_THROW(a.send_request(request.data(), 0, "nobody"), std::invalid_argument);
    EXPECT_THROW(a.send_file(request.data(), 6, nullptr, 10, "nobody"), std::invalid_argument);
}
