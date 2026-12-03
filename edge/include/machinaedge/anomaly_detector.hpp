#pragma once
#include "machinaedge/anomaly.hpp"
#include "machinaedge/diagnosis_engine.hpp"
#include "machinaedge/id_generator.hpp"
#include "machinaedge/machine_config.hpp"
#include "machinaedge/rolling_stats.hpp"
#include "machinaedge/sample.hpp"

#include <chrono>
#include <cstddef>
#include <map>
#include <optional>
#include <vector>
namespace machinaedge {
/// `stale_data` is reported after this many poll intervals without a successful read (req. 5.5).
inline constexpr int kStaleAfterPollIntervals = 3;
/// A baseline this flat cannot support a z-score (it would divide by about zero).
inline constexpr double kMinBaselineStddev = 1e-9;
struct Baseline {
    std::size_t count{0};
    double mean{0.0};
    double stddev{0.0};
};
/// Edge anomaly detection for one machine (requirements 5 and 5A). It needs no network and no
/// cloud AI: its only inputs are the machine config, the samples it is given and an id source.
///
/// Rules:
///  - Thresholds: a value strictly beyond a limit is `threshold_high`/`threshold_low`, `critical`
///    beyond a critical limit, otherwise `warning`. A `suspect` value is still checked against
///    limits (a reading far past a critical limit must not be hidden), and the message says so.
///  - One event per excursion: a new event only when a metric enters a limit from normal, changes
///    direction, or escalates above the highest severity reached in that excursion.
///  - Statistical outliers (`high`): |z| above `z_score_threshold` against the rolling baseline of
///    the previous `window_size` good samples, only once that window is full. One event per run of
///    consecutive outliers. `suspect` samples never enter the baseline and are not scored.
///  - Failures: `stale_data` (warning) after 3 poll intervals without a good poll and
///    `communication_loss` (critical) once consecutive failures exceed `max_retries`. Each is
///    reported once per outage and re-armed by the next successful poll.
///  - Diagnosis: see DiagnosisEngine. It is attached to events that complete a rule.
///
/// Not thread safe: use one detector per machine from that machine's polling thread.
class AnomalyDetector {
  public:
    /// `ids` must outlive the detector.
    AnomalyDetector(MachineConfig config, IIdGenerator& ids);
    /// Evaluate a successful poll. Events carry the sample timestamp.
    [[nodiscard]] std::vector<AnomalyEvent> evaluate(const Sample& sample);
    /// Report a failed poll at `now` with the poller's current consecutive failure count.
    [[nodiscard]] std::vector<AnomalyEvent>
    record_failure(std::chrono::system_clock::time_point now, int consecutive_failures);
    /// Current rolling baseline of a metric (good samples only); empty before any good sample.
    [[nodiscard]] std::optional<Baseline> baseline(Metric metric) const;
    [[nodiscard]] const MachineConfig& config() const noexcept {
        return config_;
    }

  private:
    struct Excursion {
        Direction direction{Direction::kHigh};
        Severity peak{Severity::kWarning};
    };
    struct MetricState {
        explicit MetricState(std::size_t window) : stats(window) {}
        RollingStats stats;
        std::optional<Excursion> excursion;
        bool outlier_active{false};
    };
    struct Level {
        Direction direction{Direction::kHigh};
        Severity severity{Severity::kWarning};
        double limit{0.0};
    };
    [[nodiscard]] MetricState& state_for(Metric metric);
    [[nodiscard]] std::optional<Level> classify(Metric metric, double value) const;
    void check_threshold(const Sample& sample, Metric metric, const MetricReading& reading,
                         std::vector<AnomalyEvent>& events);
    void check_outlier(const Sample& sample, Metric metric, const MetricReading& reading,
                       std::vector<AnomalyEvent>& events);
    [[nodiscard]] AnomalyEvent make_event(AnomalyKind kind, Severity severity,
                                          std::chrono::system_clock::time_point at);
    MachineConfig config_;
    IIdGenerator* ids_;  ///< Not owned.
    DiagnosisEngine diagnosis_;
    std::map<Metric, MetricState> metrics_;
    std::optional<std::chrono::system_clock::time_point> last_success_;
    std::optional<std::chrono::system_clock::time_point> first_failure_;
    bool stale_reported_{false};
    bool loss_reported_{false};
};
}  // namespace machinaedge
