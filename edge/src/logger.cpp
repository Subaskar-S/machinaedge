#include "machinaedge/logger.hpp"

#include "machinaedge/time_format.hpp"

#include <nlohmann/json.hpp>

#include <ostream>
namespace machinaedge {
std::string_view to_string(LogLevel level) noexcept {
    switch (level) {
    case LogLevel::kDebug:
        return "debug";
    case LogLevel::kInfo:
        return "info";
    case LogLevel::kWarn:
        return "warn";
    case LogLevel::kError:
        break;
    }
    return "error";
}
Logger::Logger(std::ostream& output, const IClock& clock, LogLevel minimum)
    : output_(&output), clock_(&clock), minimum_(minimum) {}
void Logger::set_minimum(LogLevel minimum) {
    const std::scoped_lock lock(mutex_);
    minimum_ = minimum;
}
void Logger::log(LogLevel level, std::string_view event) {
    log(level, event, nlohmann::json::object());
}
void Logger::log(LogLevel level, std::string_view event, const nlohmann::json& fields) {
    {
        const std::scoped_lock lock(mutex_);
        if (level < minimum_) {
            return;
        }
    }
    nlohmann::json line{
        {"ts", format_utc_timestamp(clock_->now())}, {"level", to_string(level)}, {"event", event}};
    if (fields.is_object()) {
        for (const auto& [key, value] : fields.items()) {
            line.emplace(key, value);  // the reserved keys above win over a caller field
        }
    }
    // error_handler_t::replace: a stray non-UTF-8 byte from a device must not lose the log line.
    const std::string text = line.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    const std::scoped_lock lock(mutex_);
    *output_ << text << '\n' << std::flush;
}
}  // namespace machinaedge
