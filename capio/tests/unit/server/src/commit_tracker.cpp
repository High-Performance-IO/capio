#include "storage/file/commit_tracker.hpp"

#include <gtest/gtest.h>

TEST(CommitTrackerTest, DefaultCountersAreEmptyAndClosed) {
    CommitTracker tracker;
    EXPECT_TRUE(tracker.closed());
    EXPECT_TRUE(tracker.deletable());
    EXPECT_EQ(tracker.openCount(), 0U);
    EXPECT_EQ(tracker.closeCount(), 0U);
    EXPECT_EQ(tracker.directoryFileCount(), 0U);
    EXPECT_EQ(tracker.expectedDirectoryFileCount(), 0U);
}

TEST(CommitTrackerTest, TracksOpenCloseThresholdAndDeletion) {
    CommitTracker tracker(2);
    EXPECT_FALSE(tracker.closed());
    tracker.open();
    EXPECT_FALSE(tracker.deletable());
    tracker.close();
    EXPECT_TRUE(tracker.deletable());
    EXPECT_FALSE(tracker.closed());
    tracker.open();
    tracker.close();
    EXPECT_TRUE(tracker.closed());
    EXPECT_EQ(tracker.openCount(), 0U);
    EXPECT_EQ(tracker.closeCount(), 2U);

    tracker.close();
    EXPECT_FALSE(tracker.closed());
    EXPECT_EQ(tracker.openCount(), 0U);
}

TEST(CommitTrackerTest, CloseWithoutOpenDoesNotUnderflow) {
    CommitTracker tracker(2);
    tracker.close();
    EXPECT_EQ(tracker.openCount(), 0U);
    EXPECT_TRUE(tracker.deletable());
    tracker.open();
    EXPECT_FALSE(tracker.deletable());
    tracker.close();
    EXPECT_TRUE(tracker.closed());
}

TEST(CommitTrackerTest, DirectoryExpectedCountIncludesDotEntries) {
    CommitTracker tracker(3, 0);
    EXPECT_EQ(tracker.expectedDirectoryFileCount(), 5U);
    tracker.incrementDirectoryFileCount();
    tracker.incrementDirectoryFileCount(4);
    EXPECT_EQ(tracker.directoryFileCount(), 5U);
    tracker.decrementDirectoryFileCount();
    EXPECT_EQ(tracker.directoryFileCount(), 4U);
    for (int i = 0; i < 10; ++i) {
        tracker.decrementDirectoryFileCount();
    }
    EXPECT_EQ(tracker.directoryFileCount(), 0U);
}
