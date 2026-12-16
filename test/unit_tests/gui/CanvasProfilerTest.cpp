#include <gtest/gtest.h>

#include "gui/widgets/CanvasProfiler.h"

TEST(CanvasProfiler, eventTimeIsReconstructedFromTheDispatchTime) {
    // Event 7ms older than the dispatch (dispatch at 1'000'000us = 1000ms)
    EXPECT_EQ(CanvasProfiler::eventTimeUs(true, 993, 1'000'000), 993'000);
}

TEST(CanvasProfiler, eventTimeIsUnknownOffWaylandOrWithoutTimestamp) {
    EXPECT_EQ(CanvasProfiler::eventTimeUs(false, 993, 1'000'000), 0);
    EXPECT_EQ(CanvasProfiler::eventTimeUs(true, 0, 1'000'000), 0);
}

TEST(CanvasProfiler, eventTimeFromAnotherClockIsRejected) {
    // 10s or more in the past, or in the future (wrapped age): not the compositor's monotonic clock
    EXPECT_EQ(CanvasProfiler::eventTimeUs(true, 1000, 11'000'000), 0);
    EXPECT_EQ(CanvasProfiler::eventTimeUs(true, 2000, 1'000'000), 0);
}

TEST(CanvasProfiler, eventTimeHandlesThe32BitMillisecondWrap) {
    // dispatch at 2^32 + 5 ms, event stamped 3 ms before the wrap-around: age 8 ms
    const gint64 dispatchUs = ((gint64(1) << 32) + 5) * 1000;
    EXPECT_EQ(CanvasProfiler::eventTimeUs(true, 0xFFFFFFFDu, dispatchUs), (gint64(1) << 32) * 1000 - 3000);
}
