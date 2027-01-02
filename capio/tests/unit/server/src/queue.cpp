#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <list>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "common/env.hpp"
#include "common/queue.hpp"

namespace {

/// @brief A queue name unique to this process. Without a leading '/': the queue prefixes the
/// workflow name to it
std::string queue_name(const std::string &what) {
    return "capio_queue_test_" + what + "_" + std::to_string(getpid());
}

constexpr long SLOTS = 16;

/**
 * @brief Send @p count integers from a producer thread to this one, through a queue of SLOTS
 * elements. Each side has its own object on the queue, as a client and the server do.
 */
void send_integers(const std::string &name, const int count) {
    CircularBuffer<int> consumer(name, SLOTS, sizeof(int), "test");
    CircularBuffer<int> producer(name, SLOTS, sizeof(int), "test");

    std::thread thread([&] {
        for (int i = 0; i < count; ++i) {
            producer.write(&i);
        }
    });

    for (int i = 0; i < count; ++i) {
        int received = -1;
        consumer.read(&received);
        EXPECT_EQ(received, i);
    }
    thread.join();
}

/// @brief Check a transfer with a final partial slot for one queue element type.
template <typename T> void check_partial_transfer(const std::string &name) {
    CircularBuffer<T> queue(name, 2, 4, "test");
    std::array<T, 8> sent{};
    std::array<T, 8> received{};
    std::memcpy(sent.data(), "abcdef", 6);
    queue.write(sent.data(), 6);
    queue.read(received.data(), 6);
    EXPECT_EQ(std::memcmp(sent.data(), received.data(), 6), 0);
}

} // namespace

TEST(QueueTest, ElementsArriveInOrderWithoutFillingTheQueue) {
    send_integers(queue_name("partial"), SLOTS / 2);
}

TEST(QueueTest, ElementsArriveInOrderWhenTheQueueIsFilled) {
    send_integers(queue_name("full"), SLOTS);
}

TEST(QueueTest, ElementsArriveInOrderWhenTheQueueWrapsAroundManyTimes) {
    send_integers(queue_name("wrap"), SLOTS * 256);
}

TEST(QueueTest, ElementsOfSeveralBytesArriveWhole) {
    constexpr int COUNT      = SLOTS * 64;
    constexpr long ELEM_SIZE = 6;
    const std::string name   = queue_name("strings");
    CircularBuffer<char> consumer(name, SLOTS, ELEM_SIZE, "test");
    CircularBuffer<char> producer(name, SLOTS, ELEM_SIZE, "test");
    const auto element = [](const int i) { return "ciao" + std::to_string(i % 10); };

    std::thread thread([&] {
        for (int i = 0; i < COUNT; ++i) {
            producer.write(element(i).c_str());
        }
    });

    for (int i = 0; i < COUNT; ++i) {
        std::array<char, ELEM_SIZE> received{};
        consumer.read(received.data());
        EXPECT_STREQ(received.data(), element(i).c_str());
    }
    thread.join();
}

TEST(QueueTest, NothingIsLostWithSeveralProducers) {
    constexpr int PRODUCERS = 4, COUNT = SLOTS * 64;
    const std::string name = queue_name("producers");
    CircularBuffer<int> consumer(name, SLOTS, sizeof(int), "test");

    // All the objects attach before any producer starts, and live until all have ended: destroying
    // one removes the names of the queue, and one that attached after that would get a new queue
    std::list<CircularBuffer<int>> queues;
    std::vector<std::thread> producers;
    for (int p = 0; p < PRODUCERS; ++p) {
        auto &queue = queues.emplace_back(name, SLOTS, sizeof(int), "test");
        producers.emplace_back([&queue] {
            for (int i = 0; i < COUNT; ++i) {
                queue.write(&i);
            }
        });
    }

    long sum = 0;
    for (int i = 0; i < PRODUCERS * COUNT; ++i) {
        int received = 0;
        consumer.read(&received);
        sum += received;
    }
    for (auto &producer : producers) {
        producer.join();
    }
    EXPECT_EQ(sum, PRODUCERS * (static_cast<long>(COUNT) * (COUNT - 1) / 2));
}

TEST(QueueTest, DirectSlotsAndPartialTransfersPreserveBytes) {
    const std::string name = queue_name("direct_partial");
    SPSCQueue queue(name, 2, 4, "test");

    char *reserved = queue.reserve();
    std::memcpy(reserved, "abcd", 4);
    char *fetched = queue.fetch();
    EXPECT_EQ(std::string(fetched, 4), "abcd");

    constexpr std::array<char, 6> sent{'a', 'b', 'c', 'd', 'e', 'f'};
    queue.write(sent.data(), sent.size());
    std::array<char, 6> received{};
    queue.read(received.data(), received.size());
    EXPECT_EQ(received, sent);

    check_partial_transfer<char>(queue_name("partial_char"));
    check_partial_transfer<int>(queue_name("partial_int"));
    check_partial_transfer<long>(queue_name("partial_long"));
}
