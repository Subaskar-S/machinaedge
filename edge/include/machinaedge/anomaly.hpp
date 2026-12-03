#pragma once

#include "machinaedge/metric.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace machinaedge {

enum class AnomalyKind : std::uint8_t {
    kThresholdHigh,
    kThresholdLow,
    kStatisticalOutlier,
    kStaleData,
    kCommunicationLoss
};

/// warning < high < critical (contracts: common.v1 severity).
enum class Severity : std::uint8_t { kWarning, kHigh, kCritical };

[[nodiscard]] std::string_view to_string(AnomalyKind kind) noexcept;
[[nodiscard]] std::string_view to_string(Severity severity) noexcept;

/// Advisory likely cause from the edge rule engine. Never triggers an action.
struct Diagnosis {
    std::string rule_id;
    std::string likely_cause;
    std::string recommended_inspection;
    std::vector<std::string> evidence;
};

/// An anomaly detected on the edge. Fields follow anomaly-event.v1; the gateway id is added when
/// the event is serialised. Machine-level kinds (stale data, communication loss) carry no metric.
struct AnomalyEvent {
    std::string event_id;  ///< UUID, unique; consumers de-duplicate on it.
    std::string machine_id;
    std::chrono::system_clock::time_point timestamp;
    AnomalyKind kind{AnomalyKind::kThresholdHigh};
    Severity severity{Severity::kWarning};
    std::optional<Metric> metric;
    std::optional<double> value;
    std::optional<double> threshold;
    std::optional<double> baseline_mean;
    std::optional<double> baseline_stddev;
    std::optional<double> z_score;
    std::string message;
    std::optional<Diagnosis> diagnosis;
    std::optional<std::chrono::system_clock::time_point> resolved_at;
};

}  // namespace machinaedge
