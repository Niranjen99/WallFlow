#include <gtest/gtest.h>

#include "wallflow/load_failures.hpp"

using wallflow::LoadFailures;
using Next = LoadFailures::Next;

TEST(LoadFailures, AFailedNextVideoIsSkipped) {
    LoadFailures failures;
    EXPECT_EQ(failures.waiting_failed(false), Next::LoadAgain);
    EXPECT_FALSE(failures.must_switch());  // the video on screen can still loop
    EXPECT_FALSE(failures.stopped());
}

TEST(LoadFailures, AFailedLoopStartMeansTheVideoOnScreenIsGone) {
    // The v0.5.3 bug: the video on screen was deleted, its loop restart failed, and the engine
    // loaded the same loop start again and again. Now the next load must be another video.
    LoadFailures failures;
    EXPECT_EQ(failures.waiting_failed(true), Next::LoadAgain);
    EXPECT_TRUE(failures.must_switch());
}

TEST(LoadFailures, StopsAfterTenFailuresInARow) {
    // However the failures come, the engine loads at most kMax times, then waits: no busy loop.
    LoadFailures failures;
    for (int i = 1; i < LoadFailures::kMax; ++i) {
        EXPECT_EQ(failures.waiting_failed(i % 2 == 0), Next::LoadAgain) << i;
    }
    EXPECT_EQ(failures.waiting_failed(true), Next::Stop);
    EXPECT_TRUE(failures.stopped());
    EXPECT_EQ(failures.waiting_failed(false), Next::Stop);  // stays stopped
}

TEST(LoadFailures, ShownFailuresCountToo) {
    LoadFailures failures;
    for (int i = 1; i < LoadFailures::kMax; ++i) {
        EXPECT_EQ(failures.shown_failed(), Next::LoadAgain);
    }
    EXPECT_EQ(failures.shown_failed(), Next::Stop);
}

TEST(LoadFailures, ASwitchStartsAgain) {
    LoadFailures failures;
    failures.waiting_failed(true);
    failures.waiting_failed(false);
    failures.switched();
    EXPECT_EQ(failures.in_a_row(), 0);
    EXPECT_FALSE(failures.must_switch());  // the new video on screen exists
    EXPECT_FALSE(failures.stopped());
}

TEST(LoadFailures, RetryAfterStoppingKeepsTheGoneVideo) {
    // Stopped, then the user changes the interval or copies a video in: try again, but still
    // never restart the loop of the deleted file on screen.
    LoadFailures failures;
    for (int i = 0; i < LoadFailures::kMax; ++i) {
        failures.waiting_failed(true);
    }
    ASSERT_TRUE(failures.stopped());
    failures.retry();
    EXPECT_FALSE(failures.stopped());
    EXPECT_EQ(failures.in_a_row(), 0);
    EXPECT_TRUE(failures.must_switch());
}

TEST(LoadFailures, NothingToSwitchToStops) {
    LoadFailures failures;
    failures.waiting_failed(true);
    failures.stop();  // the deleted video was the last one
    EXPECT_TRUE(failures.stopped());
    failures.retry();  // a video was copied into the folder
    EXPECT_FALSE(failures.stopped());
}
