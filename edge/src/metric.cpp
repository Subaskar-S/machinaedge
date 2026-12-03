#include "machinaedge/metric.hpp"

namespace machinaedge {
namespace {

struct MetricInfo {
    Metric metric;
    std::string_view name;
    std::string_view unit;
};

constexpr std::array<MetricInfo, 6> kMetricTable{{
    {Metric::kTemperature, "temperature", "celsius"},
    {Metric::kVibration, "vibration", "mm/s"},
    {Metric::kPressure, "pressure", "bar"},
    {Metric::kMotorSpeed, "motor_speed", "rpm"},
    {Metric::kCurrent, "current", "ampere"},
    {Metric::kVoltage, "voltage", "volt"},
}};

const MetricInfo& info_for(Metric metric) noexcept {
    for (const MetricInfo& info : kMetricTable) {
        if (info.metric == metric) {
            return info;
        }
    }
    return kMetricTable.front();  // unreachable: the table covers every enumerator
}

}  // namespace

std::string_view metric_name(Metric metric) noexcept {
    return info_for(metric).name;
}

std::string_view canonical_unit(Metric metric) noexcept {
    return info_for(metric).unit;
}

std::optional<Metric> parse_metric(std::string_view name) noexcept {
    for (const MetricInfo& info : kMetricTable) {
        if (info.name == name) {
            return info.metric;
        }
    }
    return std::nullopt;
}

}  // namespace machinaedge
