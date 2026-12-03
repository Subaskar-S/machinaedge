#pragma once

#include "machinaedge/metric.hpp"

#include <chrono>
#include <cstdint>
#include <map>
#include <string>

namespace machinaedge {

/// good: inside the configured valid range. suspect: outside it. The value is kept unchanged
/// (never clamped); suspect values are excluded from anomaly baselines (requirement 2.5, 5.3).
enum class Quality : std::uint8_t { kGood, kSuspect };

struct MetricReading {
    double value{0.0};
    Quality quality{Quality::kGood};
};

/// One consistent set of readings from one machine, in canonical engineering units.
struct Sample {
    std::string machine_id;
    std::chrono::system_clock::time_point
        timestamp;  ///< When the gateway started reading the machine.
    std::map<Metric, MetricReading> readings;
};

}  // namespace machinaedge
