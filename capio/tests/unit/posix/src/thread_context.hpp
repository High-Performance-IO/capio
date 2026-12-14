#ifndef CAPIO_TEST_UNIT_POSIX_THREAD_CONTEXT_HPP
#define CAPIO_TEST_UNIT_POSIX_THREAD_CONTEXT_HPP

#include <gtest/gtest.h>

#include "utils/thread_context.hpp"

// The caches and the requests set their own pointers, and clear them only if still on them
TEST(ThreadContextTest, AContextClearsOnlyThePointersThatAreOnIt) {
    thread_context                   = new ThreadContext(4500);
    const ThreadContext *const older = thread_context;
    Cache *const older_cache         = cache;
    ClientRequests *const older_sent = client_requests;

    thread_context = new ThreadContext(4501);
    EXPECT_NE(cache, older_cache);
    EXPECT_NE(client_requests, older_sent);

    delete older;
    EXPECT_NE(thread_context, nullptr);
    EXPECT_NE(cache, nullptr);
    EXPECT_NE(client_requests, nullptr);

    delete thread_context;
    EXPECT_EQ(thread_context, nullptr);
    EXPECT_EQ(cache, nullptr);
    EXPECT_EQ(client_requests, nullptr);
}

#endif // CAPIO_TEST_UNIT_POSIX_THREAD_CONTEXT_HPP
