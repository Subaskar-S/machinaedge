#include "machinaedge/text_checks.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace machinaedge;

TEST(TextChecks, Identifier) {
    for (const char* good : {"machine-01", "m1", "gateway-01", "a0", "legacy-press-02"}) {
        EXPECT_TRUE(is_identifier(good)) << good;
    }
    for (const char* bad :
         {"", "m", "-machine", "Machine", "machine_01", "machine 01", "machine/01", "é1"}) {
        EXPECT_FALSE(is_identifier(bad)) << bad;
    }
    EXPECT_TRUE(is_identifier(std::string(63, 'a')));
    EXPECT_FALSE(is_identifier(std::string(64, 'a')));
}

TEST(TextChecks, SnakeId) {
    EXPECT_TRUE(is_snake_id("bearing_wear"));
    EXPECT_TRUE(is_snake_id("r2"));
    for (const char* bad : {"", "r", "1rule", "Rule", "rule-one", "rule one"}) {
        EXPECT_FALSE(is_snake_id(bad)) << bad;
    }
    EXPECT_TRUE(is_snake_id(std::string(64, 'a')));
    EXPECT_FALSE(is_snake_id(std::string(65, 'a')));
}

TEST(TextChecks, Uuid) {
    EXPECT_TRUE(is_uuid("6f1c2a52-8d3e-4b7a-9c11-0a1b2c3d4e01"));
    for (const char* bad :
         {"", "6F1C2A52-8D3E-4B7A-9C11-0A1B2C3D4E01", "6f1c2a528d3e4b7a9c110a1b2c3d4e01",
          "6f1c2a52-8d3e-4b7a-9c11-0a1b2c3d4e0", "6f1c2a52-8d3e-4b7a-9c11-0a1b2c3d4e0g",
          "6f1c2a52_8d3e_4b7a_9c11_0a1b2c3d4e01"}) {
        EXPECT_FALSE(is_uuid(bad)) << bad;
    }
}

TEST(TextChecks, TimestampMustEndInZNotAnyOtherCharacter) {
    // Same length as a valid timestamp, so only the suffix check can reject these.
    for (const char* wrong_suffix :
         {"2026-12-04T10:30:00z", "2026-12-04T10:30:00X", "2026-12-04T10:30:000",
          "2026-12-04T10:30:00 ", "2026-12-04T10:30:00.250z", "2026-12-04T10:30:00.250+"}) {
        EXPECT_FALSE(is_utc_timestamp(wrong_suffix)) << wrong_suffix;
    }
}

TEST(TextChecks, UtcTimestamp) {
    for (const char* good :
         {"2026-12-04T10:30:00Z", "2026-12-04T10:30:00.250Z", "2026-12-04T10:30:00.123456Z"}) {
        EXPECT_TRUE(is_utc_timestamp(good)) << good;
    }
    for (const char* bad :
         {"", "2026-12-04T10:30:00", "2026-12-04T10:30:00+05:30", "2026-12-04 10:30:00Z",
          "2026-13-04T10:30:00Z", "2026-12-32T10:30:00Z", "2026-12-04T24:00:00Z",
          "2026-12-04T10:60:00Z", "2026-12-04T10:30:60Z", "2026-12-04T10:30:00.Z",
          "2026-12-04T10:30:00.1234567Z", "26-12-04T10:30:00Z", "2026-12-04T10:30:0xZ"}) {
        EXPECT_FALSE(is_utc_timestamp(bad)) << bad;
    }
}

}  // namespace
