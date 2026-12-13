#ifndef CAPIO_TEST_UNIT_POSIX_BROADCAST_FLUSH_HPP
#define CAPIO_TEST_UNIT_POSIX_BROADCAST_FLUSH_HPP

#include <gtest/gtest.h>

#include <fcntl.h>

// Expose internal cache state so the test can reconstruct the pending-buffer scenario
// without adding production API.
#define private public
#include "utils/caches.hpp"
#undef private

#include "test_cache.hpp"
#include "test_client_requests.hpp"
#include "utils/data.hpp"
#include "utils/filesystem.hpp"

#include "handlers/capio_syscall_adapter.hpp"

class ReadCacheCloseTest : public testing::Test {
  protected:
    static void SetUpTestSuite() { init_filesystem(); }

    static void TearDownTestSuite() {
        TestCache::close();
        TestClientRequests::close();
        destroy_filesystem();
    }

    // Reproduce the per-thread client state: request buffers plus the caches, and a read
    // cache that holds a pending, not-yet-flushed buffer on fd. Each test uses its own
    // tid so the shared-memory buffer names do not collide.
    static int PreparePendingReadCache(const long tid) {
        constexpr int fd = 2;
        client_requests  = new ClientRequests(tid);
        initialize_data_queues(tid);
        fd_table->add(fd, "/capio/file_0.dat", 0, 0, O_RDONLY, false);
        TestCache::reads()._lines[0] = {fd, nullptr, 200, 100, 0};
        // The pending flush() sends a seek request; supply the reply it awaits.
        constexpr off64_t reply      = 0;
        TestClientRequests::responses().write(&reply);
        return fd;
    }

    static bool ReadCacheHasPendingData(ReadCache &cache) {
        for (const auto &line : cache._lines) {
            if (line.fd != -1) {
                return true;
            }
        }
        return false;
    }
};

// A read cache holding pending data on an fd that is then closed must have that data
// flushed during close, so nothing survives to point at the removed descriptor.
TEST_F(ReadCacheCloseTest, CloseFlushesPendingReadDataBeforeDeletingFd) {
    const int fd = PreparePendingReadCache(/*tid*/ 1);

    EXPECT_NO_THROW(CapioSyscallAdapter::close(fd, 0, 0, 0, 0, 0));
    EXPECT_FALSE(fd_table->contains(fd));
    EXPECT_FALSE(ReadCacheHasPendingData(TestCache::reads()));

    // A later teardown flush is then a no-op on the closed fd.
    EXPECT_NO_THROW(cache->flushReads());
}

#endif // CAPIO_TEST_UNIT_POSIX_BROADCAST_FLUSH_HPP