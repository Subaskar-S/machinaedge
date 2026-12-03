#include "machinaedge/time_format.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <regex>
#include <string>

namespace {

using machinaedge::format_utc_timestamp;
using namespace std::chrono;

system_clock::time_point at_unix_millis(long long millis) {
    return system_clock::time_point{duration_cast<system_clock::duration>(milliseconds{millis})};
}

TEST(TimeFormat, EpochAndKnownInstants) {
    EXPECT_EQ(format_utc_timestamp(at_unix_millis(0)), "1970-01-01T00:00:00.000Z");
    EXPECT_EQ(format_utc_timestamp(at_unix_millis(1796378400250LL)), "2026-12-04T10:00:00.250Z");
    EXPECT_EQ(format_utc_timestamp(at_unix_millis(951782400000LL)),
              "2000-02-29T00:00:00.000Z");  // leap day
    EXPECT_EQ(format_utc_timestamp(at_unix_millis(1798761599999LL)), "2026-12-31T23:59:59.999Z");
}

TEST(TimeFormat, TruncatesSubMillisecondsInsteadOfRounding) {
    const auto time = at_unix_millis(1796378400250LL) + microseconds{999};
    EXPECT_EQ(format_utc_timestamp(time), "2026-12-04T10:00:00.250Z");
}

TEST(TimeFormat, MatchesTheSchemaTimestampPattern) {
    const std::regex schema_pattern(R"(^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(\.\d{1,6})?Z$)");
    for (long long millis = 0; millis < 4102444800000LL; millis += 86399123456LL) {
        EXPECT_TRUE(std::regex_match(format_utc_timestamp(at_unix_millis(millis)), schema_pattern));
    }
}

}  // namespace
