#pragma once
// Helpers shared by the anomaly detector and diagnosis tests.
#include "machinaedge/anomaly.hpp"
#include "machinaedge/anomaly_detector.hpp"
#include "machinaedge/machine_config.hpp"
#include "machinaedge/messages.hpp"
#include "machinaedge/sample.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "storage_test_support.hpp"
#include "test_support.hpp"
namespace machinaedge::testing {
inline constexpr double kNormalTemperature = 65.0;
inline constexpr double kNormalVibration = 2.0;
inline constexpr double kNormalPressure = 4.5;
inline constexpr double kNormalMotorSpeed = 1450.0;
inline constexpr double kNormalCurrent = 8.0;
inline constexpr double kNormalVoltage = 230.0;
/// The shipped compressor config: warning/critical limits, three diagnosis rules.
inline MachineConfig shipped_compressor_config() {
    return load_machine_config_file(repo_path("config/machines/machine-01.json")).config.value();
}
inline std::chrono::system_clock::time_point at_second(int seconds) {
    return std::chrono::system_clock::time_point{std::chrono::seconds{1796378400 + seconds}};
}
/// A normal compressor sample at `at_second(seconds)`; `changes` replace single readings.
inline Sample normal_sample(int seconds, const std::map<Metric, MetricReading>& changes = {},
                            const std::string& machine_id = "machine-01") {
    Sample sample;
    sample.machine_id = machine_id;
    sample.timestamp = at_second(seconds);
    sample.readings = {{Metric::kTemperature, {kNormalTemperature, Quality::kGood}},
                       {Metric::kVibration, {kNormalVibration, Quality::kGood}},
                       {Metric::kPressure, {kNormalPressure, Quality::kGood}},
                       {Metric::kMotorSpeed, {kNormalMotorSpeed, Quality::kGood}},
                       {Metric::kCurrent, {kNormalCurrent, Quality::kGood}},
                       {Metric::kVoltage, {kNormalVoltage, Quality::kGood}}};
    for (const auto& [metric, reading] : changes) {
        sample.readings[metric] = reading;
    }
    return sample;
}
inline MetricReading good(double value) {
    return {value, Quality::kGood};
}
inline MetricReading suspect(double value) {
    return {value, Quality::kSuspect};
}
inline std::vector<AnomalyEvent> of_kind(const std::vector<AnomalyEvent>& events,
                                         AnomalyKind kind) {
    std::vector<AnomalyEvent> found;
    std::ranges::copy_if(events, std::back_inserter(found),
                         [kind](const AnomalyEvent& event) { return event.kind == kind; });
    return found;
}
inline bool is_threshold(const AnomalyEvent& event) {
    return event.kind == AnomalyKind::kThresholdHigh || event.kind == AnomalyKind::kThresholdLow;
}
/// Detector plus the id source it needs, with the config adjustable before construction.
class DetectorHarness {
  public:
    explicit DetectorHarness(MachineConfig config = shipped_compressor_config())
        : detector_(std::make_unique<AnomalyDetector>(std::move(config), ids_)) {}
    AnomalyDetector& detector() {
        return *detector_;
    }
    std::vector<AnomalyEvent> feed(const Sample& sample) {
        auto events = detector_->evaluate(sample);
        for (const AnomalyEvent& event : events) {
            const auto serialised = serialize_anomaly("gateway-01", event);
            EXPECT_TRUE(serialised.ok()) << "event does not serialise: " << event.message;
        }
        return events;
    }

  private:
    SequentialIds ids_;
    std::unique_ptr<AnomalyDetector> detector_;
};
/// The shipped config with a smaller baseline window and the given z-score threshold.
inline MachineConfig config_with_window(std::size_t window, double z_threshold = 3.0) {
    MachineConfig config = shipped_compressor_config();
    config.anomaly.window_size = window;
    config.anomaly.z_score_threshold = z_threshold;
    return config;
}
}  // namespace machinaedge::testing
