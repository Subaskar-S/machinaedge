#pragma once

#include <chrono>
#include <string>

namespace machinaedge {

/// Format as UTC ISO 8601 with millisecond precision and a "Z" suffix, for example
/// "2026-12-04T10:30:00.250Z". Matches common.v1.schema.json timestamp_utc. Truncates, never rounds
/// up.
[[nodiscard]] std::string format_utc_timestamp(std::chrono::system_clock::time_point time);

}  // namespace machinaedge
