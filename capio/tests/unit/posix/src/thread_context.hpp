#ifndef CAPIO_TEST_UNIT_POSIX_THREAD_CONTEXT_HPP
#define CAPIO_TEST_UNIT_POSIX_THREAD_CONTEXT_HPP

#include <gtest/gtest.h>

#include "utils/thread_context.hpp"

// The pointers are set by who makes the context, not by the context or what it holds
TEST(ThreadContextTest, MakingAndDestroyingAContextSetsNoGlobalPointer) {
    const ThreadContext *const context  = thread_context;
    const Cache *const caches           = cache;
    const ClientRequests *const request = client_requests;
    {
        ThreadContext local(4500);
        EXPECT_NE(&local.getCache(), caches);
        EXPECT_NE(&local.getRequests(), request);
        EXPECT_EQ(thread_context, context);
        EXPECT_EQ(cache, caches);
        EXPECT_EQ(client_requests, request);
    }
    EXPECT_EQ(thread_context, context);
    EXPECT_EQ(cache, caches);
    EXPECT_EQ(client_requests, request);
}

#endif // CAPIO_TEST_UNIT_POSIX_THREAD_CONTEXT_HPP
