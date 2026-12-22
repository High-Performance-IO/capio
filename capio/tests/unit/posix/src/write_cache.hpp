#ifndef CAPIO_TEST_UNIT_POSIX_WRITE_CACHE_HPP
#define CAPIO_TEST_UNIT_POSIX_WRITE_CACHE_HPP

#include <gtest/gtest.h>

#include <climits>
#include <fcntl.h>
#include <memory>
#include <semaphore.h>
#include <stdexcept>
#include <string>
#include <vector>

#include "common/env.hpp"
#include "test_cache.hpp"
#include "test_client_requests.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

/*
 * When a write reaches the server: the data is collected in a line, which is sent once it is full
 * or cannot take the next write. There is no server: a test reads the requests, and the data from
 * the server's end of the queue.
 */
class WriteCacheTest : public testing::Test {
  protected:
    static constexpr int FD = 5;

    long tid                  = 0;
    sem_t *requests_available = nullptr;
    // The server's end of the data queue. One for the whole test: destroying it removes the queue,
    // with the data not read yet.
    std::unique_ptr<SPSCQueue> server;

    static void SetUpTestSuite() {
        process_state = new ProcessState();
        fd_table      = &process_state->getFdTable();
    }
    static void TearDownTestSuite() {
        delete process_state;
        process_state = nullptr;
        fd_table      = nullptr;
    }

    void SetUp() override {
        static long next_tid = 3900;
        tid                  = next_tid++;
        thread_context       = new ThreadContext(tid);
        cache                = &thread_context->getCache();
        client_requests      = &thread_context->getRequests();
        server = std::make_unique<SPSCQueue>(SHM_SPSC_PREFIX_WRITE + std::to_string(tid),
                                             get_cache_lines(), get_cache_line_size(),
                                             get_capio_workflow_name());
        const std::string channel = get_capio_workflow_name() + SHM_SEM_ELEMS + SHM_COMM_CHAN_NAME;
        requests_available        = sem_open(channel.c_str(), 0);
        ASSERT_NE(requests_available, SEM_FAILED);
        fd_table->add(FD, "/capio/write_cache.dat", 0, 0, O_WRONLY, false);
    }

    void TearDown() override {
        fd_table->remove(FD);
        sem_close(requests_available);
        server.reset();
        delete thread_context;
        thread_context  = nullptr;
        cache           = nullptr;
        client_requests = nullptr;
    }

    int pendingRequests() const {
        int value = 0;
        sem_getvalue(requests_available, &value);
        return value;
    }

    // The next request must announce `count` bytes, and the queue must hold them
    void expectSent(const std::vector<char> &expected) const {
        const auto count = static_cast<long>(expected.size());
        char request[CAPIO_REQ_MAX_SIZE];
        TestClientRequests::requests().read(request);
        char wanted[CAPIO_REQ_MAX_SIZE];
        sprintf(wanted, "%04d %ld %d %ld", CAPIO_REQUEST_WRITE, tid, FD, count);
        EXPECT_STREQ(request, wanted);

        std::vector<char> received(expected.size());
        server->read(received.data(), count);
        EXPECT_EQ(received, expected);
    }
};

TEST_F(WriteCacheTest, ALineIsSentOnceItIsFull) {
    const std::vector<char> line(get_cache_line_size(), 'a');
    const auto half = static_cast<off64_t>(line.size() / 2);

    cache->write(FD, line.data(), half);
    EXPECT_EQ(pendingRequests(), 0);
    cache->write(FD, line.data() + half, static_cast<off64_t>(line.size()) - half);

    ASSERT_EQ(pendingRequests(), 1);
    expectSent(line);
    EXPECT_EQ(fd_table->offset(FD), static_cast<off64_t>(line.size()));
}

TEST_F(WriteCacheTest, AWriteThatDoesNotFitSendsTheLineFirst) {
    const std::vector<char> first(100, 'a');
    const std::vector<char> second(get_cache_line_size(), 'b');

    cache->write(FD, first.data(), static_cast<off64_t>(first.size()));
    cache->write(FD, second.data(), static_cast<off64_t>(second.size()));

    // the second write takes a whole line, so it is sent too
    ASSERT_EQ(pendingRequests(), 2);
    expectSent(first);
    expectSent(second);
}

TEST_F(WriteCacheTest, AnEmptyWriteSendsNothing) {
    cache->write(FD, "", 0);
    cache->flushWrites();

    EXPECT_EQ(pendingRequests(), 0);
    EXPECT_EQ(fd_table->offset(FD), 0);
}

TEST_F(WriteCacheTest, AReadOfSsizeMaxIsRefused) {
    EXPECT_THROW(cache->read(FD, nullptr, SSIZE_MAX), std::runtime_error);
    EXPECT_EQ(pendingRequests(), 0);
}

#endif // CAPIO_TEST_UNIT_POSIX_WRITE_CACHE_HPP
