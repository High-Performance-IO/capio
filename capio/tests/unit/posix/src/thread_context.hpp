#ifndef CAPIO_TEST_UNIT_POSIX_THREAD_CONTEXT_HPP
#define CAPIO_TEST_UNIT_POSIX_THREAD_CONTEXT_HPP

#include <gtest/gtest.h>

#include <thread>

#include <linux/sched.h>
#include <signal.h>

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

// The child of a fork makes no context at a fork, a clone or a call that CAPIO leaves to the
// kernel: fork() holds the locks that making it needs. Making it needs the server, so the system
// call tests cover it. The flag is the thread's: a thread plays the child
TEST(ThreadContextTest, AForkedChildWaitsForAHandledCallThatIsNoFork) {
    std::thread child([] {
        EXPECT_FALSE(ThreadContext::isCreatingProcess());
        ThreadContext::deferSetup(true);
        EXPECT_TRUE(ThreadContext::isCreatingProcess());
        EXPECT_EQ(thread_context, nullptr);

        EXPECT_TRUE(ThreadContext::settle(false, false)); // a call CAPIO leaves to the kernel
        EXPECT_TRUE(ThreadContext::settle(true, true));   // a fork, which holds the locks
        EXPECT_TRUE(ThreadContext::isCreatingProcess());
        EXPECT_EQ(thread_context, nullptr);
    });
    child.join();
}

// A child that shares the memory of the caller, and is no thread, is noted by the caller: the
// parent itself runs on, and the child (another thread id, not played here) goes to the kernel
// until it execs
TEST(ThreadContextTest, ACloneThatSharesTheMemoryIsNotedByItsParent) {
    std::thread parent([] {
        ThreadContext::noteClone(CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD);
        EXPECT_FALSE(ThreadContext::isCreatingProcess()); // a thread
        ThreadContext::noteClone(SIGCHLD);
        EXPECT_FALSE(ThreadContext::isCreatingProcess()); // memory of its own
        ThreadContext::noteClone(CLONE_VM | CLONE_VFORK | SIGCHLD);
        EXPECT_TRUE(ThreadContext::isCreatingProcess());
        EXPECT_TRUE(ThreadContext::settle(true, false)); // the parent: the child has ended
        EXPECT_FALSE(ThreadContext::isCreatingProcess());
    });
    parent.join();
}

#endif // CAPIO_TEST_UNIT_POSIX_THREAD_CONTEXT_HPP
