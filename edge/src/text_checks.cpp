#include "machinaedge/text_checks.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>

namespace machinaedge {
namespace {

bool is_lower_alnum(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

bool is_hex_lower(char c) noexcept {
    return is_digit(c) || (c >= 'a' && c <= 'f');
}

/// Parse exactly `count` digits from `text` at `start`; nullopt if any is not a digit.
std::optional<int> digits(std::string_view text, std::size_t start, std::size_t count) {
    constexpr int kBase = 10;
    if (start + count > text.size()) {
        return std::nullopt;
    }
    int value = 0;
    for (const char c : text.substr(start, count)) {
        if (!is_digit(c)) {
            return std::nullopt;
        }
        value = (value * kBase) + (c - '0');
    }
    return value;
}

}  // namespace

/// ^[a-z0-9][a-z0-9-]{1,62}$
bool is_identifier(std::string_view text) {
    constexpr std::size_t kMin = 2;
    constexpr std::size_t kMax = 63;
    if (text.size() < kMin || text.size() > kMax || !is_lower_alnum(text.front())) {
        return false;
    }
    return std::ranges::all_of(text, [](char c) { return is_lower_alnum(c) || c == '-'; });
}

/// ^[a-z][a-z0-9_]{1,63}$
bool is_snake_id(std::string_view text) {
    constexpr std::size_t kMin = 2;
    constexpr std::size_t kMax = 64;
    if (text.size() < kMin || text.size() > kMax || text.front() < 'a' || text.front() > 'z') {
        return false;
    }
    return std::ranges::all_of(text, [](char c) { return is_lower_alnum(c) || c == '_'; });
}

bool is_uuid(std::string_view text) {
    constexpr std::size_t kLength = 36;
    constexpr std::array<std::size_t, 4> kDashes{8, 13, 18, 23};
    if (text.size() != kLength) {
        return false;
    }
    for (std::size_t i = 0; i < kLength; ++i) {
        const bool dash = std::ranges::find(kDashes, i) != kDashes.end();
        if (dash ? text.at(i) != '-' : !is_hex_lower(text.at(i))) {
            return false;
        }
    }
    return true;
}

/// YYYY-MM-DDTHH:MM:SS[.f{1,6}]Z (UTC only, offsets are rejected).
bool is_utc_timestamp(std::string_view text) {
    constexpr std::size_t kBaseLength = 19;  // YYYY-MM-DDTHH:MM:SS
    constexpr std::size_t kMaxFractionDigits = 6;
    constexpr int kMaxMonth = 12;
    constexpr int kMaxDay = 31;
    constexpr int kMaxHour = 23;
    constexpr int kMaxMinuteOrSecond = 59;
    if (text.size() <= kBaseLength || text.back() != 'Z') {
        return false;
    }
    const auto year = digits(text, 0, 4);
    const auto month = digits(text, 5, 2);
    const auto day = digits(text, 8, 2);
    const auto hour = digits(text, 11, 2);
    const auto minute = digits(text, 14, 2);
    const auto second = digits(text, 17, 2);
    const bool separators = text.at(4) == '-' && text.at(7) == '-' && text.at(10) == 'T' &&
                            text.at(13) == ':' && text.at(16) == ':';
    if (!separators || !year || !month || !day || !hour || !minute || !second) {
        return false;
    }
    const std::string_view fraction = text.substr(kBaseLength, text.size() - kBaseLength - 1);
    if (!fraction.empty() &&
        (fraction.front() != '.' || fraction.size() < 2 ||
         fraction.size() - 1 > kMaxFractionDigits || !digits(fraction, 1, fraction.size() - 1))) {
        return false;
    }
    return *month >= 1 && *month <= kMaxMonth && *day >= 1 && *day <= kMaxDay &&
           *hour <= kMaxHour && *minute <= kMaxMinuteOrSecond && *second <= kMaxMinuteOrSecond;
}

}  // namespace machinaedge
