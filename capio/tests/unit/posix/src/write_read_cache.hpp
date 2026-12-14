#ifndef CAPIO_TEST_UNIT_POSIX_WRITE_READ_CACHE_HPP
#define CAPIO_TEST_UNIT_POSIX_WRITE_READ_CACHE_HPP

#include <gtest/gtest.h>

#include <fcntl.h>

// Expose internal cache state so the test can reconstruct a read cache holding prefetched data
// without adding production API.
#define private public
#include "utils/cache.hpp"
#undef private

#include "test_cache.hpp"
#include "test_client_requests.hpp"
#include "utils/process_state.hpp"
#include "utils/thread_context.hpp"

#include "handlers/capio_write.hpp"

/*
 * A process that reads one file and writes another (a pipeline stage) alternates read() and
 * write(). The read cache prefetches a whole line of the input; a write to the output cannot make
 * those bytes stale, so it must not drop them: dropping them costs a seek request now and a new
 * line fetch at the next read, for every write.
 */
class WriteReadCacheTest : public testing::Test {
  protected:
    static constexpr int INPUT_FD  = 3;
    static constexpr int OUTPUT_FD = 4;

    static void SetUpTestSuite() {
        process_state = new ProcessState();
        fd_table      = &process_state->getFdTable();
    }

    // The descriptor table outlives a test: drop this test's descriptors so the next one can
    // bind the same numbers to other files.
    void TearDown() override {
        for (const int fd : {INPUT_FD, OUTPUT_FD}) {
            if (fd_table->contains(fd)) {
                fd_table->remove(fd);
            }
        }
    }

    static void TearDownTestSuite() {
        delete thread_context;
        thread_context  = nullptr;
        cache           = nullptr;
        client_requests = nullptr;
        delete process_state;
        process_state = nullptr;
        fd_table      = nullptr;
    }

    // Client state of a thread whose read cache holds prefetched, not yet consumed bytes of
    // input_path on INPUT_FD. Each test uses its own tid so the shared-memory buffer names do not
    // collide.
    static void PrepareReadCacheWithPrefetchedInput(const long tid, const char *input_path) {
        thread_context  = new ThreadContext(tid);
        cache           = &thread_context->getCache();
        client_requests = &thread_context->getRequests();
        fd_table->add(INPUT_FD, input_path, 0, 0, O_RDONLY, false);
        TestCache::reads()._lines[0] = {INPUT_FD, nullptr, 256 * 1024, 8192, 0};
        // If the cache is flushed, flush() sends a seek request: supply the reply it awaits
        // so the test cannot block without a server.
        constexpr off64_t reply      = 0;
        TestClientRequests::responses().write(&reply);
    }

    static bool ReadCacheHasPrefetchedData() { return TestCache::reads()._lines[0].fd == INPUT_FD; }
};

TEST_F(WriteReadCacheTest, WriteToAnotherFileKeepsPrefetchedReadData) {
    PrepareReadCacheWithPrefetchedInput(/*tid*/ 11, "/capio/p0_0.dat");
    fd_table->add(OUTPUT_FD, "/capio/p1_0.dat", 0, 0, O_WRONLY, false);

    const char data[8] = "payload";
    EXPECT_EQ(CapioWrite::write(OUTPUT_FD, data, sizeof(data), 11),
              static_cast<off64_t>(sizeof(data)));

    EXPECT_TRUE(ReadCacheHasPrefetchedData())
        << "a write to p1_0.dat dropped the prefetched bytes of p0_0.dat";
    EXPECT_EQ(TestCache::reads()._lines[0].offset, 8192);
}

TEST_F(WriteReadCacheTest, WriteToTheCachedFileDropsPrefetchedReadData) {
    PrepareReadCacheWithPrefetchedInput(/*tid*/ 12, "/capio/inout_0.dat");
    // Another descriptor of the same file (as after dup() or a second open()).
    fd_table->add(OUTPUT_FD, "/capio/inout_0.dat", 0, 0, O_WRONLY, false);

    const char data[8] = "payload";
    EXPECT_EQ(CapioWrite::write(OUTPUT_FD, data, sizeof(data), 12),
              static_cast<off64_t>(sizeof(data)));

    // The write may change bytes the cache holds: they must not be served afterwards.
    EXPECT_FALSE(ReadCacheHasPrefetchedData());
}

#endif // CAPIO_TEST_UNIT_POSIX_WRITE_READ_CACHE_HPP
