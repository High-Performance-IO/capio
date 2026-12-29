#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstring>
#include <functional>
#include <future>
#include <pthread.h>
#include <stdexcept>
#include <thread>

#include "storage/capio_file.hpp"
#include "storage/capio_file_guard.hpp"
#include "utils/thread_manager.hpp"

namespace {

using namespace std::chrono_literals;

/// @brief Wait, at most 5s, for every thread of @p manager to end: a manager must outlive them
bool ends(const ThreadManager &manager) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!manager.running().empty()) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

} // namespace

TEST(ThreadManagerTest, AThreadDoesNotGetTheTerminationSignals) {
    ThreadManager manager;
    std::promise<sigset_t> thread_mask;
    ASSERT_TRUE(manager.startWaiter("the mask", [&thread_mask] {
        sigset_t mask;
        pthread_sigmask(SIG_BLOCK, nullptr, &mask);
        thread_mask.set_value(mask);
    }));
    const sigset_t mask = thread_mask.get_future().get();
    for (const int signal : {SIGTERM, SIGINT, SIGQUIT, SIGPIPE}) {
        EXPECT_EQ(sigismember(&mask, signal), 1) << strsignal(signal);
    }

    // The caller gets them again
    sigset_t caller;
    pthread_sigmask(SIG_BLOCK, nullptr, &caller);
    EXPECT_EQ(sigismember(&caller, SIGTERM), 0);
    EXPECT_TRUE(ends(manager));
}

TEST(ThreadManagerTest, AThreadGetsItsArguments) {
    ThreadManager manager;
    std::promise<int> sum;
    int by_reference = 0;
    ASSERT_TRUE(manager.startTask(
        "a sum",
        [](std::promise<int> *result, const int a, const int b, int &reference) {
            reference = a;
            result->set_value(a + b);
        },
        &sum, 40, 2, std::ref(by_reference)));
    EXPECT_EQ(sum.get_future().get(), 42);
    EXPECT_TRUE(ends(manager));
    EXPECT_EQ(by_reference, 40); // std::ref passes a reference, as with std::thread
}

TEST(ThreadManagerTest, AThreadIsKnownUntilItEnds) {
    ThreadManager manager;
    std::promise<void> release;
    ASSERT_TRUE(manager.startWaiter("open of /f by 1: its creation",
                                    [ready = release.get_future().share()] { ready.wait(); }));
    const auto running = manager.running();
    ASSERT_EQ(running.size(), 1);
    EXPECT_EQ(running[0].kind, ThreadManager::Kind::WAITER);
    EXPECT_EQ(running[0].name, "open of /f by 1: its creation");

    release.set_value();
    EXPECT_TRUE(ends(manager));
}

TEST(ThreadManagerTest, StopWaitsForTheTasks) {
    ThreadManager manager;
    std::atomic<bool> done = false;
    ASSERT_TRUE(manager.startTask("a slow task", [&done] {
        std::this_thread::sleep_for(100ms);
        done = true;
    }));
    EXPECT_TRUE(manager.stop(5s));
    EXPECT_TRUE(done);
    EXPECT_TRUE(ends(manager));
}

TEST(ThreadManagerTest, StopDoesNotWaitForTheWaiters) {
    ThreadManager manager;
    std::promise<void> release;
    ASSERT_TRUE(manager.startWaiter("a file nobody produces",
                                    [ready = release.get_future().share()] { ready.wait(); }));
    const auto start = std::chrono::steady_clock::now();
    EXPECT_TRUE(manager.stop(5s));
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);
    EXPECT_EQ(manager.running().size(), 1); // logged, still running

    release.set_value();
    EXPECT_TRUE(ends(manager));
}

TEST(ThreadManagerTest, StopGivesUpOnATaskAfterItsTimeout) {
    ThreadManager manager;
    std::promise<void> release;
    ASSERT_TRUE(manager.startTask("a stuck task",
                                  [ready = release.get_future().share()] { ready.wait(); }));
    EXPECT_FALSE(manager.stop(100ms));

    release.set_value();
    EXPECT_TRUE(ends(manager));
}

TEST(ThreadManagerTest, NoThreadStartsAfterStop) {
    ThreadManager manager;
    EXPECT_TRUE(manager.stop(0ms));
    std::atomic<bool> ran = false;
    EXPECT_FALSE(manager.startWaiter("too late", [&ran] { ran = true; }));
    EXPECT_FALSE(manager.startTask("too late", [&ran] { ran = true; }));
    std::this_thread::sleep_for(50ms);
    EXPECT_FALSE(ran);
    EXPECT_TRUE(manager.running().empty());
}

TEST(ThreadManagerTest, ATaskThatStopsTheManagerDoesNotWaitForItself) {
    // A fault in a task runs the teardown on that task
    ThreadManager manager;
    std::promise<std::pair<bool, std::chrono::steady_clock::duration>> stopped;
    ASSERT_TRUE(manager.startTask("a faulty task", [&manager, &stopped] {
        const auto start = std::chrono::steady_clock::now();
        const bool all   = manager.stop(5s);
        stopped.set_value({all, std::chrono::steady_clock::now() - start});
    }));
    const auto [all, took] = stopped.get_future().get();
    EXPECT_TRUE(all);
    EXPECT_LT(took, 1s);
    EXPECT_TRUE(ends(manager));
}

TEST(ThreadManagerTest, TheServerHasOne) { EXPECT_EQ(&thread_manager(), &thread_manager()); }

TEST(ThreadManagerTest, AWaiterIsNamedAfterItsRequest) {
    EXPECT_EQ(thread_name("open", "/a/b", 1234, "its creation").client, 1234);
    EXPECT_EQ(thread_name("open", "/a/b", 1234, "its creation").name,
              "open of /a/b by 1234: its creation");
    EXPECT_EQ(thread_name("read", "/a/b", std::string("node1"), "its data"),
              "read of /a/b for node1: its data");
}

TEST(PollBackoffTest, ThePauseDoublesUpToTheMaximum) {
    ThreadManager manager;
    manager.setMaxPollInterval(std::chrono::milliseconds(5));
    auto backoff = manager.pollBackoff();
    for (const int expected : {1, 2, 4, 5, 5}) {
        EXPECT_EQ(backoff.delay(), std::chrono::milliseconds(expected));
        backoff.wait();
    }
}

TEST(ThreadManagerTest, AReleasedWaiterDoesNotAnswer) {
    ThreadManager manager;
    std::promise<void> wake;
    int answers = 0, releases = 0;
    ASSERT_TRUE(manager.startReleasable(
        {"waits", 7}, [&releases] { ++releases; }, [&wake] { wake.get_future().wait(); },
        [&answers] { ++answers; }));
    const auto waiter = manager.running().at(0);
    EXPECT_EQ(waiter.client, 7);
    EXPECT_TRUE(waiter.releasable);
    EXPECT_FALSE(waiter.released);
    EXPECT_EQ(waiter.state, ThreadManager::WaiterState::Active);
    manager.release(waiter.id);
    EXPECT_EQ(releases, 1);
    EXPECT_FALSE(manager.running().at(0).releasable);
    EXPECT_TRUE(manager.running().at(0).released);
    EXPECT_EQ(manager.running().at(0).state, ThreadManager::WaiterState::Released);
    EXPECT_THROW(manager.release(waiter.id), std::runtime_error); // once only
    wake.set_value();
    EXPECT_TRUE(ends(manager));
    EXPECT_EQ(answers, 0);
    EXPECT_EQ(releases, 1);
    EXPECT_THROW(manager.release(waiter.id), std::runtime_error); // it ended
}

TEST(ThreadManagerTest, AWaiterThatAnswersCannotBeReleased) {
    ThreadManager manager;
    std::promise<void> answering, end;
    ASSERT_TRUE(manager.startReleasable(
        "answers", [] { ADD_FAILURE() << "released"; }, [] {},
        [&] {
            answering.set_value();
            end.get_future().wait();
        }));
    answering.get_future().wait();
    EXPECT_FALSE(manager.running().at(0).releasable);
    EXPECT_EQ(manager.running().at(0).state, ThreadManager::WaiterState::Completed);
    EXPECT_THROW(manager.release(manager.running().at(0).id), std::runtime_error);
    end.set_value();
    EXPECT_TRUE(ends(manager));
}

TEST(ThreadManagerTest, AWaiterWithoutAnAnswerForItCannotBeReleased) {
    ThreadManager manager;
    std::promise<void> wake;
    const auto woken = wake.get_future().share();
    std::atomic<int> answers{0};
    ASSERT_TRUE(manager.startWaiter("plain", [woken] { woken.wait(); }));
    ASSERT_TRUE(manager.startReleasable(
        {"empty", 7}, nullptr, [woken] { woken.wait(); }, [&answers] { ++answers; }));
    for (const auto &waiter : manager.running()) {
        EXPECT_FALSE(waiter.releasable) << waiter.name;
        EXPECT_THROW(manager.release(waiter.id), std::runtime_error) << waiter.name;
    }
    wake.set_value();
    EXPECT_TRUE(ends(manager));
    EXPECT_EQ(answers, 1);
}

TEST(ThreadManagerTest, AReleaseThatRacesWithTheAnswerAnswersOnce) {
    ThreadManager manager;
    int released = 0;
    for (int i = 0; i < 2000; ++i) {
        std::atomic<int> answers{0};
        std::promise<void> wake;
        ASSERT_TRUE(manager.startReleasable(
            "races", [&answers] { ++answers; }, [&wake] { wake.get_future().wait(); },
            [&answers] { ++answers; }));
        const auto id = manager.running().at(0).id;
        std::thread waker([&wake] { wake.set_value(); });
        try {
            manager.release(id);
            ++released;
        } catch (const std::runtime_error &) { // it was late
        }
        waker.join();
        ASSERT_TRUE(ends(manager));
        ASSERT_EQ(answers, 1);
    }
    RecordProperty("released", released);
}

TEST(ThreadManagerTest, RunningSnapshotsAreSafeWhileWaitersAreReleasedAndEnd) {
    ThreadManager manager;
    std::atomic<bool> done{false};
    std::atomic<int> snapshots{0};
    std::atomic<int> failures{0};
    std::promise<void> snapshot_started;
    auto snapshot_started_future = snapshot_started.get_future();
    std::thread snapshotter([&] {
        const auto initial = manager.running();
        if (!initial.empty()) {
            ++failures;
        }
        ++snapshots;
        snapshot_started.set_value();
        while (!done.load()) {
            const auto threads = manager.running();
            for (std::size_t i = 0; i < threads.size(); ++i) {
                const auto &thread = threads[i];
                if (thread.id == 0 || (thread.released && thread.releasable) ||
                    thread.released != (thread.state == ThreadManager::WaiterState::Released) ||
                    (thread.releasable && thread.state != ThreadManager::WaiterState::Active) ||
                    (i > 0 && threads[i - 1].id >= thread.id)) {
                    ++failures;
                }
            }
            ++snapshots;
        }
    });
    snapshot_started_future.wait();

    for (int i = 0; i < 100; ++i) {
        std::promise<void> wake;
        auto wake_future = wake.get_future().share();
        std::atomic<int> answers{0};
        if (!manager.startReleasable(
                "snapshot", [&answers] { ++answers; }, [wake_future] { wake_future.wait(); },
                [&answers] { ++answers; })) {
            ++failures;
            break;
        }
        const auto threads = manager.running();
        if (threads.size() != 1) {
            ++failures;
            wake.set_value();
            ends(manager);
            break;
        }
        try {
            manager.release(threads.front().id);
        } catch (const std::runtime_error &) {
            ++failures;
        }
        wake.set_value();
        if (!ends(manager) || answers.load() != 1) {
            ++failures;
        }
    }

    done = true;
    snapshotter.join();
    EXPECT_EQ(failures.load(), 0);
    EXPECT_GT(snapshots.load(), 0);
}

TEST(ThreadManagerTest, TerminalTransitionsHaveOneWinner) {
    ThreadManager manager;
    std::promise<void> wake;
    ASSERT_TRUE(manager.startWaiter("wait", [&wake] { wake.get_future().wait(); }));
    const auto id = manager.running().at(0).id;

    EXPECT_TRUE(manager.completeWaiter(id));
    EXPECT_FALSE(manager.cancelWaiter(id));
    EXPECT_THROW(manager.release(id), std::runtime_error);
    wake.set_value();
    ASSERT_TRUE(ends(manager));

    std::promise<void> cancelled_wake;
    ASSERT_TRUE(manager.startWaiter("cancelled",
                                    [&cancelled_wake] { cancelled_wake.get_future().wait(); }));
    const auto cancelled = manager.running().at(0).id;
    EXPECT_TRUE(manager.cancelWaiter(cancelled));
    EXPECT_FALSE(manager.completeWaiter(cancelled));
    EXPECT_THROW(manager.release(cancelled), std::runtime_error);
    cancelled_wake.set_value();
    EXPECT_TRUE(ends(manager));
}

TEST(ThreadManagerTest, FileTeardownFinishesAStoppedWaitWithoutAnAnswer) {
    ThreadManager manager;
    auto *file = new CapioFile;
    std::promise<void> waiting;
    auto waiting_future = waiting.get_future();
    std::atomic<int> answers{0};
    std::atomic<int> releases{0};

    ASSERT_TRUE(manager.startReleasable(
        "file wait", [&releases] { ++releases; },
        [file, &waiting] {
            CapioFileGuard guarded_file(*file);
            waiting.set_value();
            guarded_file.waitForCommit();
        },
        [&answers] { ++answers; }));
    waiting_future.wait();

    ASSERT_TRUE(manager.stop(0ms));
    const auto snapshot = manager.running();
    ASSERT_EQ(snapshot.size(), 1U);
    EXPECT_EQ(snapshot.front().state, ThreadManager::WaiterState::Cancelled);

    delete file; // wakes the wait and waits for its guard before destroying the CVs
    EXPECT_TRUE(ends(manager));
    EXPECT_EQ(answers.load(), 0);
    EXPECT_EQ(releases.load(), 0);
}

TEST(ThreadManagerTest, UnknownWaitersCannotChangeStateOrBeReleased) {
    ThreadManager manager;

    EXPECT_FALSE(manager.completeWaiter(999));
    EXPECT_FALSE(manager.cancelWaiter(999));
    EXPECT_THROW(manager.release(999), std::runtime_error);
}

TEST(ThreadManagerTest, ATaskCannotBeReleased) {
    ThreadManager manager;
    std::promise<void> wake;
    const auto wake_future = wake.get_future().share();
    ASSERT_TRUE(manager.startTask("task", [wake_future] { wake_future.wait(); }));
    const auto task = manager.running().at(0);

    EXPECT_THROW(manager.release(task.id), std::runtime_error);
    wake.set_value();
    EXPECT_TRUE(ends(manager));
}
