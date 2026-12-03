#pragma once
#include "machinaedge/clock.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <iosfwd>
#include <mutex>
#include <string_view>
namespace machinaedge {
enum class LogLevel : std::uint8_t { kDebug, kInfo, kWarn, kError };
[[nodiscard]] std::string_view to_string(LogLevel level) noexcept;
/// Structured logs: one JSON object per line with `ts`, `level`, `event` and the given fields.
/// Thread-safe; lines are never interleaved. Never logs secrets: callers pass only what is safe.
class Logger {
  public:
    /// `output` and `clock` must outlive the logger. Lines below `minimum` are dropped.
    Logger(std::ostream& output, const IClock& clock, LogLevel minimum = LogLevel::kInfo);
    /// Change the threshold, for example once the configuration has been read.
    void set_minimum(LogLevel minimum);
    void log(LogLevel level, std::string_view event);
    void log(LogLevel level, std::string_view event, const nlohmann::json& fields);

  private:
    std::ostream* output_;
    const IClock* clock_;
    LogLevel minimum_;
    std::mutex mutex_;
};
}  // namespace machinaedge
