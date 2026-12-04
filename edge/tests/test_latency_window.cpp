#include "machinaedge/latency_window.hpp"

#include <gtest/gtest.h>
namespace {
using machinaedge::LatencyWindow;
TEST(LatencyWindow, IsZeroWhenEmpty) {
    const LatencyWindow window(10);
    EXPECT_EQ(window.size(), 0U);
    EXPECT_EQ(window.percentile(0.99), 0);
    EXPECT_EQ(window.max(), 0);
}
TEST(LatencyWindow, UsesNearestRankPercentiles) {
    LatencyWindow window(100);
    for (int value = 1; value <= 100; ++value) {
        window.add(value);
    }
    EXPECT_EQ(window.percentile(0.50), 50);
    EXPECT_EQ(window.percentile(0.99), 99);
    EXPECT_EQ(window.percentile(1.0), 100);
    EXPECT_EQ(window.percentile(0.0), 1);
    EXPECT_EQ(window.max(), 100);
}
TEST(LatencyWindow, ForgetsTheOldestValuesOnceFull) {
    LatencyWindow window(3);
    for (const int value : {1000, 2, 3, 4}) {
        window.add(value);
    }
    EXPECT_EQ(window.size(), 3U);
    EXPECT_EQ(window.max(), 4);  // the 1000 fell out
}
TEST(LatencyWindow, CountsValuesSinceTheLastReport) {
    LatencyWindow window(5);
    window.add(1);
    window.add(2);
    EXPECT_EQ(window.unreported(), 2U);
    window.mark_reported();
    EXPECT_EQ(window.unreported(), 0U);
    window.add(3);
    EXPECT_EQ(window.unreported(), 1U);
}
TEST(LatencyWindow, ClampsOutOfRangeFractionsAndATinyCapacity) {
    LatencyWindow window(0);  // treated as 1
    window.add(7);
    window.add(9);
    EXPECT_EQ(window.size(), 1U);
    EXPECT_EQ(window.percentile(5.0), 9);
    EXPECT_EQ(window.percentile(-1.0), 9);
}
}  // namespace
