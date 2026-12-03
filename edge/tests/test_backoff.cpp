#include "machinaedge/backoff.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <limits>

namespace {

using machinaedge::backoff_delay;
using namespace std::chrono_literals;

TEST(Backoff, DoublesFromTheBaseAndCapsAtThirtySeconds) {
    EXPECT_EQ(backoff_delay(500ms, 1), 500ms);
    EXPECT_EQ(backoff_delay(500ms, 2), 1000ms);
    EXPECT_EQ(backoff_delay(500ms, 3), 2000ms);
    EXPECT_EQ(backoff_delay(500ms, 7), 30000ms);  // 32000 capped
    EXPECT_EQ(backoff_delay(500ms, 8), 30000ms);
}

TEST(Backoff, ZeroOrNegativeFailuresUseTheBase) {
    EXPECT_EQ(backoff_delay(500ms, 0), 500ms);
    EXPECT_EQ(backoff_delay(500ms, -5), 500ms);
}

TEST(Backoff, BaseAboveTheCapIsLimitedToTheCap) {
    EXPECT_EQ(backoff_delay(60000ms, 1), 30000ms);
    EXPECT_EQ(backoff_delay(30000ms, 5), 30000ms);
}

TEST(Backoff, NonPositiveBaseGivesNoDelay) {
    EXPECT_EQ(backoff_delay(0ms, 5), 0ms);
    EXPECT_EQ(backoff_delay(-100ms, 5), 0ms);
}

// Property: for every failure count (including absurd ones) the delay never decreases, never
// exceeds the cap and never overflows.
TEST(Backoff, P11_IsMonotonicBoundedAndOverflowSafe) {
    for (const auto base : {100ms, 333ms, 500ms, 1000ms, 7777ms, 29999ms}) {
        auto previous = 0ms;
        for (long failures = -3; failures <= 5000; ++failures) {
            const auto delay = backoff_delay(base, failures);
            ASSERT_GE(delay, previous) << base.count() << " " << failures;
            ASSERT_LE(delay, machinaedge::kMaxBackoff) << base.count() << " " << failures;
            ASSERT_GT(delay.count(), 0);
            previous = delay;
        }
        EXPECT_EQ(backoff_delay(base, std::numeric_limits<long>::max()), machinaedge::kMaxBackoff);
        EXPECT_EQ(backoff_delay(base, 1), base);
    }
}

}  // namespace
