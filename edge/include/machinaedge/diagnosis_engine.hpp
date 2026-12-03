#pragma once
#include "machinaedge/anomaly.hpp"
#include "machinaedge/machine_config.hpp"
#include "machinaedge/metric.hpp"

#include <chrono>
#include <map>
#include <optional>
#include <utility>
#include <vector>
namespace machinaedge {
/// Rule-based, advisory diagnosis (requirement 5A). Rules are data from the machine config.
///
/// A condition (metric, direction) is *active* when the metric was beyond a limit or a statistical
/// outlier in that direction at some moment within the rule's window before `now`. A rule matches
/// only when every one of its conditions is active. When nothing matches, no diagnosis exists:
/// the engine never invents one. It reads no network, no clock and triggers no action.
/// Not thread safe.
class DiagnosisEngine {
  public:
    explicit DiagnosisEngine(std::vector<DiagnosisRule> rules);
    /// Record that `metric` is anomalous in `direction` at `at` with reading `value`.
    void note_activity(Metric metric, Direction direction, std::chrono::system_clock::time_point at,
                       double value);
    /// The best matching rule that has (metric, direction) as one of its conditions. With several
    /// matches the rule with the most conditions wins, then the earlier one in the config.
    [[nodiscard]] std::optional<Diagnosis> diagnose(std::chrono::system_clock::time_point now,
                                                    Metric metric, Direction direction) const;

  private:
    struct Activity {
        std::chrono::system_clock::time_point at;
        double value{0.0};
    };
    using Key = std::pair<Metric, Direction>;
    [[nodiscard]] bool active(const DiagnosisCondition& condition,
                              std::chrono::system_clock::time_point now,
                              std::chrono::seconds window) const;
    std::vector<DiagnosisRule> rules_;
    std::map<Key, Activity> activity_;
};
}  // namespace machinaedge
