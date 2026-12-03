#include "machinaedge/rolling_stats.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <random>
namespace {
using machinaedge::RollingStats;
struct Reference {
    double mean{0.0};
    double stddev{0.0};
};
Reference brute_force(const std::deque<double>& window) {
    double total = 0.0;
    for (const double value : window) {
        total += value;
    }
    const double mean = total / static_cast<double>(window.size());
    double squares = 0.0;
    for (const double value : window) {
        squares += (value - mean) * (value - mean);
    }
    return {mean, std::sqrt(squares / static_cast<double>(window.size()))};
}
TEST(RollingStats, IsEmptyAndNotFullAtTheStart) {
    const RollingStats stats(5);
    EXPECT_EQ(stats.size(), 0U);
    EXPECT_FALSE(stats.full());
    EXPECT_DOUBLE_EQ(stats.mean(), 0.0);
    EXPECT_DOUBLE_EQ(stats.stddev(), 0.0);
}
TEST(RollingStats, ReportsKnownMeanAndPopulationDeviation) {
    RollingStats stats(4);
    for (const double value : {2.0, 4.0, 4.0, 6.0}) {
        stats.add(value);
    }
    EXPECT_TRUE(stats.full());
    EXPECT_DOUBLE_EQ(stats.mean(), 4.0);
    EXPECT_NEAR(stats.stddev(), std::sqrt(2.0), 1e-12);  // (4+0+0+4)/4 = 2
}
TEST(RollingStats, IsFullOnlyWhenTheWindowHasCapacityValues) {
    RollingStats stats(3);
    stats.add(1.0);
    stats.add(2.0);
    EXPECT_FALSE(stats.full());
    stats.add(3.0);
    EXPECT_TRUE(stats.full());
    stats.add(4.0);
    EXPECT_EQ(stats.size(), 3U);  // never grows past the capacity
}
TEST(RollingStats, ForgetsValuesThatLeftTheWindow) {
    RollingStats stats(3);
    for (const double value : {100.0, 1.0, 2.0, 3.0}) {
        stats.add(value);
    }
    EXPECT_NEAR(stats.mean(), 2.0, 1e-9);  // the 100 is gone (incremental update, tiny rounding)
}
TEST(RollingStats, ConstantValuesGiveZeroDeviation) {
    RollingStats stats(6);
    for (int i = 0; i < 40; ++i) {
        stats.add(1450.0);
    }
    EXPECT_DOUBLE_EQ(stats.mean(), 1450.0);
    EXPECT_DOUBLE_EQ(stats.stddev(), 0.0);
}
TEST(RollingStats, AWindowSmallerThanTwoIsRaisedToTwo) {
    EXPECT_EQ(RollingStats(0).capacity(), machinaedge::kMinRollingWindow);
    EXPECT_EQ(RollingStats(1).capacity(), machinaedge::kMinRollingWindow);
}
// The incremental update must match a from-scratch computation for any window and any data, also
// after very many replacements and with values of very different magnitude.
TEST(RollingStats, IncrementalResultsMatchBruteForceOverLongRandomRuns) {
    std::mt19937 engine(42);  // fixed seed: deterministic
    for (const std::size_t capacity : {2U, 3U, 7U, 60U}) {
        for (const double magnitude : {1.0, 1450.0, 1e6}) {
            RollingStats stats(capacity);
            std::deque<double> window;
            for (int step = 0; step < 20000; ++step) {
                const auto raw = std::uniform_int_distribution<std::int32_t>(-1000, 1000)(engine);
                const double value = magnitude + (static_cast<double>(raw) / 100.0);
                stats.add(value);
                window.push_back(value);
                if (window.size() > capacity) {
                    window.pop_front();
                }
                const Reference expected = brute_force(window);
                ASSERT_NEAR(stats.mean(), expected.mean, 1e-6 * magnitude)
                    << "capacity " << capacity << " step " << step;
                ASSERT_NEAR(stats.stddev(), expected.stddev, 1e-4 * std::max(1.0, expected.stddev))
                    << "capacity " << capacity << " magnitude " << magnitude << " step " << step;
            }
        }
    }
}
}  // namespace
