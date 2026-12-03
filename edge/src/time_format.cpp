#include "machinaedge/time_format.hpp"

#include <cstddef>

namespace machinaedge {

namespace {

struct Field {
    long long value;
    std::size_t width;
};

std::string padded(Field field) {
    const auto [value, width] = field;
    std::string text = std::to_string(value);
    return text.size() >= width ? text : std::string(width - text.size(), '0') + text;
}

}  // namespace

std::string format_utc_timestamp(std::chrono::system_clock::time_point time) {
    using namespace std::chrono;
    constexpr std::size_t kYearWidth = 4;
    constexpr std::size_t kPairWidth = 2;
    constexpr std::size_t kMillisWidth = 3;
    const auto millis_since_epoch = floor<milliseconds>(time);
    const auto days_since_epoch = floor<days>(millis_since_epoch);
    const year_month_day date{sys_days{days_since_epoch}};
    const hh_mm_ss<milliseconds> clock_time{millis_since_epoch - days_since_epoch};

    return padded({static_cast<int>(date.year()), kYearWidth}) + "-" +
           padded({static_cast<unsigned>(date.month()), kPairWidth}) + "-" +
           padded({static_cast<unsigned>(date.day()), kPairWidth}) + "T" +
           padded({clock_time.hours().count(), kPairWidth}) + ":" +
           padded({clock_time.minutes().count(), kPairWidth}) + ":" +
           padded({clock_time.seconds().count(), kPairWidth}) + "." +
           padded({clock_time.subseconds().count(), kMillisWidth}) + "Z";
}

}  // namespace machinaedge
