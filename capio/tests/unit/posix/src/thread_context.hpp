#ifndef CAPIO_TEST_UNIT_POSIX_THREAD_CONTEXT_HPP
#define CAPIO_TEST_UNIT_POSIX_THREAD_CONTEXT_HPP

#include <gtest/gtest.h>

#include <fstream>
#include <string>
#include <thread>

#include <fcntl.h>
#include <linux/sched.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>

#include "common/constants.hpp"
#include "common/env.hpp"
#include "common/syscall.hpp"
#include "utils/kernel.hpp"
#include "utils/thread_context.hpp"

// common/syscall.hpp exposes Kernel::gettid() in the POSIX component without libsyscall_intercept
TEST(ThreadContextTest, KernelGettidReturnsCurrentThreadId) {
    EXPECT_EQ(Kernel::gettid(), ::syscall(SYS_gettid));
}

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

// Creating and destroying many thread contexts must not leak /proc/self/maps entries and must not
// unlink the shared request queue.
TEST(ThreadContextTest, DestroyingContextUnmapsMappingsAndKeepsSharedRequestQueue) {
    auto count_capio_maps = [] {
        std::ifstream maps("/proc/self/maps");
        std::string line;
        int count = 0;
        while (std::getline(maps, line)) {
            if (line.find(get_capio_workflow_name()) != std::string::npos) {
                ++count;
            }
        }
        return count;
    };

    const std::string workflow = get_capio_workflow_name();
    CircularBuffer<char> shared_requests(SHM_COMM_CHAN_NAME, CAPIO_REQ_BUFF_CNT, CAPIO_REQ_MAX_SIZE,
                                         workflow);
    const int baseline = count_capio_maps();

    for (int i = 0; i < 20; ++i) {
        std::thread worker([i] {
            thread_context  = new ThreadContext(4600 + i);
            cache           = &thread_context->getCache();
            client_requests = &thread_context->getRequests();
            ThreadContext::destroy();
            EXPECT_EQ(thread_context, nullptr);
            EXPECT_EQ(cache, nullptr);
            EXPECT_EQ(client_requests, nullptr);
        });
        worker.join();
    }

    EXPECT_EQ(count_capio_maps(), baseline);

    const std::string req_name = workflow + "_" + SHM_COMM_CHAN_NAME;
    const int fd               = shm_open(req_name.c_str(), O_RDWR, 0);
    EXPECT_GE(fd, 0);
    if (fd >= 0) {
        close(fd);
    }
}

#endif // CAPIO_TEST_UNIT_POSIX_THREAD_CONTEXT_HPP
