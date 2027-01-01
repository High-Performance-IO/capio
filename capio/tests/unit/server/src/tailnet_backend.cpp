#ifdef CAPIO_HAS_TAILNET
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "common/requests.hpp"
#include "remote/backend/tailnet.hpp"
#include "remote/remote_replies.hpp"
#include "test_backend.hpp"
#include "utils/capiocl_adapter.hpp"
#include "utils/server_state.hpp"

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

/// The backend gives its transport to its subclasses only: this one is for the tests
class TestableTailnetBackend : public TailnetBackend {
  public:
    using Transport = TailnetBackend::Transport;
    using Liveness  = TailnetBackend::Liveness;

    TestableTailnetBackend(std::unique_ptr<Transport> transport, std::string hostname,
                           const unsigned int port, const Liveness liveness = Liveness{})
        : TailnetBackend(std::move(transport), std::move(hostname), port, liveness) {}
};

class FakeTransport : public TestableTailnetBackend::Transport {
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
class NamedTailnetBackend : public TestableTailnetBackend {
  public:
    NamedTailnetBackend(FakeTailnet &network, const std::string &name,
                        const Liveness liveness = Liveness{})
        : TestableTailnetBackend(std::make_unique<FakeTransport>(network, name), name, 7601,
                                 liveness) {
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
    while (dialer.get_nodes().count(peer) == 0 && std::chrono::steady_clock::now() < deadline) {
        dialer.connect_to(token); // as the discovery does: a dial at a time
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
 * Two servers send each other frames larger than the socket buffers at once: neither may block.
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

/*
 * The server with the larger name only makes a short connection, if the other one is late.
 */
TEST(TailnetBackendTest, theLargerNameKnocksOnceIfThePeerDoesNotConnect) {
    class CountingTransport : public FakeTransport {
        std::atomic_int &dials;

      public:
        CountingTransport(FakeTailnet &network, std::atomic_int &dials_)
            : FakeTransport(network, "capio-b"), dials(dials_) {}
        int dial(const std::string &target, const unsigned int port) override {
            const int fd = FakeTransport::dial(target, port);
            ++dials;
            return fd;
        }
    };
    TestableTailnetBackend::Liveness liveness;
    liveness.knock = std::chrono::milliseconds(200);
    std::atomic_int dials{0};
    FakeTailnet network;
    NamedTailnetBackend a(network, "capio-a");
    TestableTailnetBackend b(std::make_unique<CountingTransport>(network, dials), "capio-b", 7601,
                             liveness);
    Pump pump_a(a), pump_b(b);

    b.connect_to("tailnet:capio-a:7601");
    b.connect_to("tailnet:capio-a:7601");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(dials, 0) << "it did not wait for the peer";
    for (int i = 0; i < 20; ++i) { // as the discovery does
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        b.connect_to("tailnet:capio-a:7601");
    }
    EXPECT_EQ(dials, 1);
    // It is not a connection between servers
    EXPECT_EQ(a.get_nodes().size(), 1u);
    EXPECT_EQ(b.get_nodes().size(), 1u);
}

TEST(TailnetBackendTest, sendingToAnUnknownPeerIsIgnoredAndBadArgumentsThrow) {
    FakeTailnet network;
    NamedTailnetBackend a(network, "capio-a");
    const std::string request = "0001 x";
    const auto expect_invalid = [](const auto &call, const char *message) {
        try {
            call();
            ADD_FAILURE() << "expected std::invalid_argument";
        } catch (const std::invalid_argument &error) {
            EXPECT_STREQ(error.what(), message);
        }
    };
    EXPECT_NO_THROW(a.send_request(request.data(), static_cast<int>(request.size()), "nobody"));
    expect_invalid([&] { a.send_request(nullptr, 5, "nobody"); }, "Invalid tailnet request");
    expect_invalid([&] { a.send_request(request.data(), 0, "nobody"); }, "Invalid tailnet request");
    expect_invalid(
        [&] {
            a.send_request(request.data(), static_cast<int>(CAPIO_SERVER_REQUEST_MAX_SIZE) + 1,
                           "nobody");
        },
        "Invalid tailnet request");
    expect_invalid([&] { a.send_file(request.data(), 6, nullptr, 10, "nobody"); },
                   "Invalid tailnet request or file buffer");
    char file[4];
    expect_invalid([&] { a.send_file(request.data(), 6, file, -1, "nobody"); },
                   "Invalid tailnet request or file buffer");
    expect_invalid(
        [&] { a.send_file(request.data(), 6, file, 4L * 1024 * 1024 * 1024 + 1, "nobody"); },
        "Invalid tailnet request or file buffer");
    EXPECT_NO_THROW(a.send_file(request.data(), 6, nullptr, 0, "nobody"));
    expect_invalid([&] { a.recv_file(file, -1, "capio-b"); }, "Invalid tailnet destination buffer");
}

/*
 * A raw socket plays the peer, to send frames that the backend never sends.
 */
namespace {

void put_u64(std::vector<unsigned char> &out, uint64_t value) {
    for (int i = 7; i >= 0; --i) {
        out.push_back(static_cast<unsigned char>(value >> (8 * i)));
    }
}

void write_frame(int fd, unsigned char type, const std::string &request, uint64_t declared_request,
                 const std::string &file = {}) {
    std::vector<unsigned char> frame{type};
    put_u64(frame, declared_request);
    put_u64(frame, file.size());
    frame.insert(frame.end(), request.begin(), request.end());
    frame.insert(frame.end(), file.begin(), file.end());
    ASSERT_EQ(send(fd, frame.data(), frame.size(), MSG_NOSIGNAL),
              static_cast<ssize_t>(frame.size()));
}

/// The hello of the server @p name, of the workflow of the tests unless @p workflow names another
void hello(int fd, const std::string &name,
           const std::string &workflow = CapioCLEngine::get().getWorkflowName()) {
    const std::string request = name + '\0' + workflow;
    write_frame(fd, 3, request, request.size());
}

template <typename Condition> bool wait_until(Condition condition, int seconds = 10) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (!condition() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return condition();
}

/// Reads until the backend closes the connection; false if it is still open after the timeout
bool closed_by_backend(int fd, int seconds = 5) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    char buffer[256];
    while (std::chrono::steady_clock::now() < deadline) {
        pollfd descriptor{fd, POLLIN, 0};
        if (poll(&descriptor, 1, 100) > 0) {
            const ssize_t size = recv(fd, buffer, sizeof(buffer), 0);
            if (size == 0 || (size < 0 && errno != EAGAIN && errno != EINTR)) {
                return true;
            }
        }
    }
    return false;
}

/// Reads the hello frame that the backend sends first, and returns what is in it
std::string read_hello(int fd) {
    unsigned char header[17];
    size_t have = 0;
    while (have < sizeof(header)) {
        const ssize_t size = recv(fd, header + have, sizeof(header) - have, 0);
        if (size <= 0) {
            return {};
        }
        have += static_cast<size_t>(size);
    }
    uint64_t length = 0;
    for (int i = 1; i <= 8; ++i) {
        length = (length << 8) | header[i];
    }
    std::string name(length, '\0');
    have = 0;
    while (have < length) {
        const ssize_t size = recv(fd, name.data() + have, length - have, 0);
        if (size <= 0) {
            return {};
        }
        have += static_cast<size_t>(size);
    }
    return header[0] == 3 ? name : std::string{};
}

/// A server with its listening thread, and a raw connection to it
struct RawFixture {
    FakeTailnet network;
    NamedTailnetBackend server;
    Pump pump;
    FakeTransport raw_transport;

    explicit RawFixture(
        const TestableTailnetBackend::Liveness liveness = TestableTailnetBackend::Liveness{})
        : server(network, "capio-b", liveness), pump(server), raw_transport(network, "raw") {}
    int connect() { return raw_transport.dial("capio-b", 7601); }
};

} // namespace

TEST(TailnetBackendProtocolTest, aWellFormedPeerIsAcceptedAndItsRequestsDelivered) {
    RawFixture f;
    testing::internal::CaptureStdout();
    const int fd = f.connect();
    EXPECT_EQ(read_hello(fd),
              std::string("capio-b") + '\0' + CapioCLEngine::get().getWorkflowName());
    hello(fd, "raw-peer");
    ASSERT_TRUE(wait_until([&] { return f.server.get_nodes().count("raw-peer") != 0; }));
    write_frame(fd, 1, "0005 ping", 9);
    Received got;
    ASSERT_TRUE(f.pump.next(got));
    EXPECT_EQ(got.source, "raw-peer");
    EXPECT_EQ(got.code, 5);
    EXPECT_EQ(got.content, "ping");

    // A request with a file
    write_frame(fd, 2, "0002 4", 6, "DATA");
    ASSERT_TRUE(f.pump.next(got));
    EXPECT_EQ(std::string(got.file.begin(), got.file.end()), "DATA");

    // Green line for the connection
    const std::string output = testing::internal::GetCapturedStdout();
    const auto at            = output.find("Successfully connected to server raw-peer");
    ASSERT_NE(at, std::string::npos) << output;
    EXPECT_NE(output.rfind("\033[1;32m", at), std::string::npos);
    close(fd);
}

TEST(TailnetBackendProtocolTest, aRequestBeforeTheHelloDropsTheConnection) {
    RawFixture f;
    const int fd = f.connect();
    write_frame(fd, 1, "0005 ping", 9);
    EXPECT_TRUE(closed_by_backend(fd));
    EXPECT_EQ(f.server.get_nodes().size(), 1u);
    close(fd);
}

TEST(TailnetBackendProtocolTest, malformedFramesDropTheConnection) {
    struct Case {
        const char *what;
        unsigned char type;
        uint64_t declared_request;
        std::string request;
    };
    const Case cases[] = {
        {"unknown type", 9, 4, "0005"},
        {"empty request", 1, 0, ""},
        {"heartbeat with a request", 4, 4, "0005"},
        {"request larger than the maximum", 1, CAPIO_SERVER_REQUEST_MAX_SIZE + 1, "0005 x"},
        {"file without the file type", 1, 6, "0005 x"},
    };
    for (const auto &c : cases) {
        RawFixture f;
        const int fd = f.connect();
        hello(fd, "raw-peer");
        ASSERT_TRUE(wait_until([&] { return f.server.get_nodes().count("raw-peer") != 0; }))
            << c.what;
        if (std::string(c.what) == "file without the file type") {
            write_frame(fd, 1, c.request, c.declared_request, "FILE");
        } else {
            write_frame(fd, c.type, c.request, c.declared_request);
        }
        EXPECT_TRUE(closed_by_backend(fd)) << c.what;
        EXPECT_TRUE(wait_until([&] { return f.server.get_nodes().size() == 1; })) << c.what;
        close(fd);
    }
}

TEST(TailnetBackendProtocolTest, aDuplicateHelloIsRejectedWithoutLosingTheFirstPeer) {
    RawFixture f;
    const int first = f.connect();
    hello(first, "raw-peer");
    ASSERT_TRUE(wait_until([&] { return f.server.get_nodes().count("raw-peer") != 0; }));

    const int second = f.connect();
    hello(second, "raw-peer");
    EXPECT_TRUE(closed_by_backend(second));
    EXPECT_EQ(f.server.get_nodes().count("raw-peer"), 1u);

    // The first connection still works
    write_frame(first, 1, "0005 ping", 9);
    Received got;
    ASSERT_TRUE(f.pump.next(got));
    EXPECT_EQ(got.source, "raw-peer");
    close(first);
    close(second);
}

TEST(TailnetBackendProtocolTest, aPeerThatDisconnectsLeavesAndCanComeBack) {
    RawFixture f;
    int fd = f.connect();
    hello(fd, "raw-peer");
    ASSERT_TRUE(wait_until([&] { return f.server.get_nodes().count("raw-peer") != 0; }));
    close(fd);
    ASSERT_TRUE(wait_until([&] { return f.server.get_nodes().count("raw-peer") == 0; }));

    fd = f.connect();
    hello(fd, "raw-peer");
    EXPECT_TRUE(wait_until([&] { return f.server.get_nodes().count("raw-peer") != 0; }));
    close(fd);
}

/*
 * Every server of a tailnet may be found, whatever its workflow: the hello tells them apart.
 */
TEST(TailnetBackendProtocolTest, aServerOfAnotherWorkflowIsNotAPeer) {
    RawFixture f;
    testing::internal::CaptureStdout();
    for (int i = 0; i < 2; ++i) { // it is found again at every poll of the discovery
        const int other = f.connect();
        hello(other, "other-peer", "another workflow");
        EXPECT_TRUE(closed_by_backend(other));
        close(other);
    }
    const int nameless = f.connect();
    write_frame(nameless, 3, "old-peer", 8); // no workflow
    EXPECT_TRUE(closed_by_backend(nameless));
    close(nameless);
    const std::string output = testing::internal::GetCapturedStdout();
    EXPECT_EQ(f.server.get_nodes().size(), 1u);
    const auto told = output.find("Ignoring server other-peer: it is of the workflow 'another");
    ASSERT_NE(told, std::string::npos) << output;
    EXPECT_EQ(output.find("Ignoring server other-peer", told + 1), std::string::npos);

    const int same = f.connect();
    hello(same, "raw-peer");
    EXPECT_TRUE(wait_until([&] { return f.server.isConnected("raw-peer"); }));
    close(same);
}

/*
 * Only the silence of a machine that crashed tells that it is gone.
 */
TEST(TailnetBackendProtocolTest, aPeerThatGoesSilentIsRemovedAndCanComeBack) {
    RawFixture f({std::chrono::milliseconds(50), std::chrono::milliseconds(500)});
    const int gone = f.connect();
    hello(gone, "raw-peer");
    ASSERT_TRUE(wait_until([&] { return f.server.get_nodes().count("raw-peer") != 0; }));
    EXPECT_TRUE(wait_until([&] { return f.server.get_nodes().count("raw-peer") == 0; }));
    EXPECT_TRUE(closed_by_backend(gone));

    const int back = f.connect();
    hello(back, "raw-peer");
    EXPECT_TRUE(wait_until([&] { return f.server.get_nodes().count("raw-peer") != 0; }));
    close(gone);
    close(back);
}

TEST(TailnetBackendProtocolTest, aClientThatWaitsForAPeerThatLeavesGetsAnError) {
    RawFixture f;
    const ScopedTestBackend scoped(&f.server);
    TestClient client(6363);
    const int fd = f.connect();
    hello(fd, "raw-peer");
    ASSERT_TRUE(wait_until([&] { return f.server.isConnected("raw-peer"); }));

    ASSERT_TRUE(remote_replies->expect(client.tid, "raw-peer", RemoteReplies::ReplyFormat::NUMBER));
    EXPECT_EQ(client.reply(std::chrono::milliseconds(100)), std::nullopt);
    close(fd);
    EXPECT_EQ(client.reply(), CAPIO_REPLY_SERVER_LOST);

    EXPECT_FALSE(
        remote_replies->expect(client.tid, "raw-peer", RemoteReplies::ReplyFormat::NUMBER));
    EXPECT_EQ(client.reply(), CAPIO_REPLY_SERVER_LOST);
}

/*
 * A machine that has just crashed does not refuse a connection: the dial takes minutes to fail.
 */
TEST(TailnetBackendTest, aDialThatDoesNotEndDelaysNeitherTheOthersNorTheEnd) {
    struct Gate {
        std::mutex lock;
        std::condition_variable changed;
        bool dialing = false, open = false, ended = false;
    };
    class StuckTransport : public FakeTransport {
        std::shared_ptr<Gate> gate;

      public:
        StuckTransport(FakeTailnet &network, std::shared_ptr<Gate> gate_)
            : FakeTransport(network, "capio-a"), gate(std::move(gate_)) {}
        int dial(const std::string &target, const unsigned int port) override {
            if (target != "capio-crashed") {
                return FakeTransport::dial(target, port);
            }
            std::unique_lock guard(gate->lock);
            gate->dialing = true;
            gate->changed.notify_all();
            gate->changed.wait(guard, [&] { return gate->open; });
            gate->ended = true;
            gate->changed.notify_all();
            return -1;
        }
    };
    const auto gate = std::make_shared<Gate>();
    FakeTailnet network;
    NamedTailnetBackend b(network, "capio-b");
    Pump pump_b(b);
    const auto stopped = [&] {
        TestableTailnetBackend a(std::make_unique<StuckTransport>(network, gate), "capio-a", 7601);
        Pump pump_a(a);
        a.connect_to("tailnet:capio-crashed:7601");
        {
            std::unique_lock guard(gate->lock);
            EXPECT_TRUE(gate->changed.wait_for(guard, std::chrono::seconds(10),
                                               [&] { return gate->dialing; }));
        }
        EXPECT_TRUE(connect_and_wait(a, "tailnet:capio-b:7601", "capio-b"));
        return std::chrono::steady_clock::now();
    }();
    EXPECT_LT(std::chrono::steady_clock::now() - stopped, std::chrono::seconds(5));

    // The dial ends after the backend
    std::unique_lock guard(gate->lock);
    gate->open = true;
    gate->changed.notify_all();
    EXPECT_TRUE(
        gate->changed.wait_for(guard, std::chrono::seconds(10), [&] { return gate->ended; }));
}

TEST(TailnetBackendProtocolTest, aPeerThatOnlySendsHeartbeatsStays) {
    RawFixture f({std::chrono::milliseconds(50), std::chrono::milliseconds(1000)});
    const int fd = f.connect();
    hello(fd, "raw-peer");
    ASSERT_TRUE(wait_until([&] { return f.server.get_nodes().count("raw-peer") != 0; }));
    for (int i = 0; i < 25; ++i) {
        write_frame(fd, 4, "", 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        ASSERT_EQ(f.server.get_nodes().count("raw-peer"), 1u) << i;
    }
    // Requests are read right after them
    write_frame(fd, 1, "0005 ping", 9);
    Received got;
    ASSERT_TRUE(f.pump.next(got));
    EXPECT_EQ(got.content, "ping");
    close(fd);
}

TEST(TailnetBackendTest, idleServersStayConnected) {
    const TestableTailnetBackend::Liveness liveness{std::chrono::milliseconds(50),
                                                    std::chrono::milliseconds(1000)};
    FakeTailnet network;
    NamedTailnetBackend a(network, "capio-a", liveness), b(network, "capio-b", liveness);
    Pump pump_a(a), pump_b(b);
    ASSERT_TRUE(connect_and_wait(a, "tailnet:capio-b:7601", "capio-b"));
    ASSERT_TRUE(wait_until([&] { return b.get_nodes().count("capio-a") != 0; }));
    for (int i = 0; i < 25; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        ASSERT_EQ(a.get_nodes().count("capio-b"), 1u) << i;
        ASSERT_EQ(b.get_nodes().count("capio-a"), 1u) << i;
    }
}

TEST(TailnetBackendProtocolTest, aPeerThatStopsReadingDoesNotBlockTheServer) {
    // The server queues a large frame for a peer that never reads, and still serves the others
    RawFixture f;
    const int slow = f.connect();
    hello(slow, "slow-peer");
    ASSERT_TRUE(wait_until([&] { return f.server.get_nodes().count("slow-peer") != 0; }));
    const int fast = f.connect();
    hello(fast, "fast-peer");
    ASSERT_TRUE(wait_until([&] { return f.server.get_nodes().count("fast-peer") != 0; }));

    std::vector<char> big(64UL * 1024 * 1024, 'x');
    const std::string request = "0002 " + std::to_string(big.size());
    f.server.send_file(request.data(), static_cast<int>(request.size()), big.data(),
                       static_cast<long>(big.size()), "slow-peer");

    // The call returned although nobody reads; another peer is still served
    write_frame(fast, 1, "0005 ping", 9);
    Received got;
    ASSERT_TRUE(f.pump.next(got));
    EXPECT_EQ(got.source, "fast-peer");
    close(slow);
    close(fast);
}

TEST(TailnetBackendProtocolTest, recvFileWithoutAPendingFileThrows) {
    FakeTailnet network;
    NamedTailnetBackend backend(network, "capio-a");
    char buffer[8];
    EXPECT_THROW(backend.recv_file(buffer, 8, "capio-b"), std::runtime_error);
    EXPECT_THROW(backend.recv_file(nullptr, 8, "capio-b"), std::invalid_argument);
    EXPECT_EQ(backend.max_file_transfer_size(), 4L * 1024 * 1024 * 1024);
}

TEST(TailnetBackendProtocolTest, theServerRefusesToStartWithoutAListener) {
    struct NoListen : TestableTailnetBackend::Transport {
        int listen(unsigned int) override { return -1; }
        int accept(int) override { return -1; }
        int dial(const std::string &, unsigned int) override { return -1; }
    };
    EXPECT_THROW(TestableTailnetBackend(std::make_unique<NoListen>(), "capio-a", 7601),
                 std::runtime_error);
}

TEST(TailnetBackendProtocolTest, aFailedDialIsReportedAndRetriedAtTheNextDiscovery) {
    FakeTailnet network; // nobody listens yet
    NamedTailnetBackend a(network, "capio-a");
    Pump pump_a(a);
    a.connect_to("tailnet:capio-b:7601");
    EXPECT_EQ(a.get_nodes().size(), 1u);

    NamedTailnetBackend b(network, "capio-b");
    Pump pump_b(b);
    EXPECT_TRUE(connect_and_wait(a, "tailnet:capio-b:7601", "capio-b"));
}

/*
 * With no configured name, a server takes the name of its machine as a valid DNS label.
 */
TEST(TailnetHostnameTest, theNameDefaultsToTheHostNameAsADnsLabel) {
    EXPECT_EQ(tailnet_hostname_from("node1"), "node1");
    EXPECT_EQ(tailnet_hostname_from("Node-1"), "node-1");
    EXPECT_EQ(tailnet_hostname_from("node1.cluster.example.org"), "node1");
    EXPECT_EQ(tailnet_hostname_from("my_host 2"), "my-host-2");
    EXPECT_EQ(tailnet_hostname_from("--odd--"), "odd");
    EXPECT_EQ(tailnet_hostname_from(std::string(100, 'a')), std::string(63, 'a'));
    EXPECT_EQ(tailnet_hostname_from(""), "capio");
    EXPECT_EQ(tailnet_hostname_from("..."), "capio");
    EXPECT_EQ(tailnet_hostname_from("___"), "capio");
}

/*
 * Servers that share the configured directory do not share the identity of their node.
 */
class TailnetIdentityTest : public testing::Test {
  protected:
    std::filesystem::path base;

    void SetUp() override {
        std::string name = (std::filesystem::temp_directory_path() / "capio-id-XXXXXX").string();
        ASSERT_NE(mkdtemp(name.data()), nullptr);
        base = name;
    }

    void TearDown() override { std::filesystem::remove_all(base); }
};

TEST_F(TailnetIdentityTest, everyServerHasItsOwnPrivateDirectory) {
    const TailnetIdentity first(base / "state", "node-0");
    const TailnetIdentity second(base / "state", "node-1");
    EXPECT_EQ(first.path(), (base / "state" / "node-0").string());
    EXPECT_EQ(second.path(), (base / "state" / "node-1").string());
    EXPECT_EQ(std::filesystem::status(first.path()).permissions(),
              std::filesystem::perms::owner_all);
}

TEST_F(TailnetIdentityTest, anIdentityIsUsedByOneServerAtATime) {
    {
        const TailnetIdentity running(base, "node-0");
        EXPECT_THROW(TailnetIdentity(base, "node-0"), TailnetIdentityInUse);
    }
    // the same server starts again, and finds what it left
    std::ofstream(base / "node-0" / "tailscaled.state") << "key";
    const TailnetIdentity again(base, "node-0");
    EXPECT_TRUE(std::filesystem::exists(again.path() + "/tailscaled.state"));
}

TEST_F(TailnetIdentityTest, aConfiguredNameDoesNotLeaveTheDirectory) {
    EXPECT_EQ(TailnetIdentity(base, "../node").path(), (base / "capio").string());
}

TEST_F(TailnetIdentityTest, aDirectoryThatCannotBeMadeIsAnError) {
    std::ofstream(base / "file") << "x";
    EXPECT_THROW(TailnetIdentity(base / "file", "node-0"), std::runtime_error);
}
#endif // CAPIO_HAS_TAILNET
