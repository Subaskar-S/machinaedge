#pragma once

#include <array>
#include <optional>
#include <string_view>

namespace machinaedge {

/// Measured quantities. Names and canonical units are fixed by contracts/schemas/common.v1.
enum class Metric { kTemperature, kVibration, kPressure, kMotorSpeed, kCurrent, kVoltage };

inline constexpr std::array<Metric, 6> kAllMetrics{Metric::kTemperature, Metric::kVibration,
                                                   Metric::kPressure,    Metric::kMotorSpeed,
                                                   Metric::kCurrent,     Metric::kVoltage};

/// Metrics every telemetry message must carry (telemetry.v1).
inline constexpr std::array<Metric, 4> kRequiredMetrics{Metric::kTemperature, Metric::kVibration,
                                                        Metric::kPressure, Metric::kMotorSpeed};

[[nodiscard]] std::string_view metric_name(Metric metric) noexcept;
[[nodiscard]] std::string_view canonical_unit(Metric metric) noexcept;
[[nodiscard]] std::optional<Metric> parse_metric(std::string_view name) noexcept;

}  // namespace machinaedge
