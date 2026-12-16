#include <cmath>

#include <gtest/gtest.h>

#include "gui/inputdevices/ScrollStepAccumulator.h"

TEST(ScrollStepAccumulator, wheelNotchIsOneStep) {
    ScrollStepAccumulator acc;
    EXPECT_EQ(acc.add(1.0), 1);
    EXPECT_EQ(acc.add(-1.0), -1);
    EXPECT_EQ(acc.add(2.0), 2);
}

TEST(ScrollStepAccumulator, smoothScrollWaitsForAWholeStep) {
    ScrollStepAccumulator acc;
    int total = 0;
    for (int i = 0; i < 9; ++i) {
        total += acc.add(0.1);
    }
    EXPECT_EQ(total, 0);
    total += acc.add(0.1);  // ten deltas of 0.1 make one step despite rounding errors
    EXPECT_EQ(total, 1);
    for (int i = 0; i < 25; ++i) {
        total += acc.add(-0.1);
    }
    EXPECT_EQ(total, -1);  // 1 - 2.5 steps: the half step is still pending
}

TEST(ScrollStepAccumulator, reversingDropsTheRemainder) {
    ScrollStepAccumulator acc;
    EXPECT_EQ(acc.add(0.6), 0);
    EXPECT_EQ(acc.add(-0.6), 0);  // the +0.6 is dropped: a pending +0.6 would cancel the -0.6
    EXPECT_EQ(acc.add(-0.6), -1);
}

TEST(ScrollStepAccumulator, resetAndIgnoredDeltas) {
    ScrollStepAccumulator acc;
    EXPECT_EQ(acc.add(0.9), 0);
    acc.reset();
    EXPECT_EQ(acc.add(0.2), 0);
    EXPECT_EQ(acc.add(0.0), 0);
    EXPECT_EQ(acc.add(std::nan("")), 0);
}
