#include "machinaedge/anomaly_detector.hpp"

#include <cmath>
#include <string>
#include <utility>

#include "number_format.hpp"
namespace machinaedge {
namespace {
std::string text(std::string_view part) {
    return std::string{part};
}
Direction direction_of(const AnomalyEvent& event) noexcept {
    if (event.kind == AnomalyKind::kThresholdLow) {
        return Direction::kLow;
    }
    if (event.kind == AnomalyKind::kStatisticalOutlier && event.z_score.value_or(0.0) < 0.0) {
        return Direction::kLow;
    }
    return Direction::kHigh;
}
bool is_metric_event(const AnomalyEvent& event) noexcept {
    return event.metric.has_value() && event.value.has_value() &&
           (event.kind == AnomalyKind::kThresholdHigh || event.kind == AnomalyKind::kThresholdLow ||
            event.kind == AnomalyKind::kStatisticalOutlier);
}
}  // namespace
AnomalyDetector::AnomalyDetector(MachineConfig config, IIdGenerator& ids)
    : config_(std::move(config)), ids_(&ids), diagnosis_(config_.diagnosis_rules) {}
AnomalyDetector::MetricState& AnomalyDetector::state_for(Metric metric) {
    return metrics_.try_emplace(metric, config_.anomaly.window_size).first->second;
}
AnomalyEvent AnomalyDetector::make_event(AnomalyKind kind, Severity severity,
                                         std::chrono::system_clock::time_point at) {
    AnomalyEvent event;
    event.event_id = ids_->new_uuid();
    event.machine_id = config_.machine_id;
    event.timestamp = at;
    event.kind = kind;
    event.severity = severity;
    return event;
}
std::optional<AnomalyDetector::Level> AnomalyDetector::classify(Metric metric, double value) const {
    const auto found = config_.thresholds.find(metric);
    if (found == config_.thresholds.end()) {
        return std::nullopt;
    }
    const Thresholds& limits = found->second;
    if (limits.critical_high && value > *limits.critical_high) {
        return Level{Direction::kHigh, Severity::kCritical, *limits.critical_high};
    }
    if (limits.warning_high && value > *limits.warning_high) {
        return Level{Direction::kHigh, Severity::kWarning, *limits.warning_high};
    }
    if (limits.critical_low && value < *limits.critical_low) {
        return Level{Direction::kLow, Severity::kCritical, *limits.critical_low};
    }
    if (limits.warning_low && value < *limits.warning_low) {
        return Level{Direction::kLow, Severity::kWarning, *limits.warning_low};
    }
    return std::nullopt;
}
void AnomalyDetector::check_threshold(const Sample& sample, Metric metric,
                                      const MetricReading& reading,
                                      std::vector<AnomalyEvent>& events) {
    MetricState& state = state_for(metric);
    const auto level = classify(metric, reading.value);
    if (!level) {
        state.excursion.reset();  // Back to normal: the next crossing is a new excursion.
        return;
    }
    diagnosis_.note_activity(metric, level->direction, sample.timestamp, reading.value);
    const bool new_excursion = !state.excursion || state.excursion->direction != level->direction;
    const bool escalation = !new_excursion && level->severity > state.excursion->peak;
    if (new_excursion) {
        state.excursion = Excursion{level->direction, level->severity};
    } else if (escalation) {
        state.excursion->peak = level->severity;
    } else {
        return;  // Same excursion, nothing worse than before: stay quiet.
    }
    const bool high = level->direction == Direction::kHigh;
    AnomalyEvent event = make_event(high ? AnomalyKind::kThresholdHigh : AnomalyKind::kThresholdLow,
                                    level->severity, sample.timestamp);
    event.metric = metric;
    event.value = reading.value;
    event.threshold = level->limit;
    event.message = text(metric_name(metric)) + " " + format_number(reading.value) + " " +
                    text(canonical_unit(metric)) + (high ? " is above the " : " is below the ") +
                    text(to_string(level->severity)) + " limit " + format_number(level->limit);
    if (reading.quality == Quality::kSuspect) {
        event.message += " (reading outside the valid range)";
    }
    events.push_back(std::move(event));
}
void AnomalyDetector::check_outlier(const Sample& sample, Metric metric,
                                    const MetricReading& reading,
                                    std::vector<AnomalyEvent>& events) {
    if (reading.quality == Quality::kSuspect) {
        return;  // Excluded from baseline statistics and not scored (requirement 5.3).
    }
    MetricState& state = state_for(metric);
    const RollingStats& stats = state.stats;
    bool outlier = false;
    double z_score = 0.0;
    if (stats.full() && stats.stddev() >= kMinBaselineStddev) {
        z_score = (reading.value - stats.mean()) / stats.stddev();
        outlier = std::abs(z_score) > config_.anomaly.z_score_threshold;
    }
    if (outlier) {
        diagnosis_.note_activity(metric, z_score > 0.0 ? Direction::kHigh : Direction::kLow,
                                 sample.timestamp, reading.value);
        if (!state.outlier_active) {
            AnomalyEvent event =
                make_event(AnomalyKind::kStatisticalOutlier, Severity::kHigh, sample.timestamp);
            event.metric = metric;
            event.value = reading.value;
            event.baseline_mean = stats.mean();
            event.baseline_stddev = stats.stddev();
            event.z_score = z_score;
            event.message = text(metric_name(metric)) + " " + format_number(reading.value) + " " +
                            text(canonical_unit(metric)) + " deviates " +
                            format_number(std::abs(z_score)) + " standard deviations from the " +
                            "baseline mean " + format_number(stats.mean());
            events.push_back(std::move(event));
        }
    }
    state.outlier_active = outlier;
    state.stats.add(reading.value);  // The sample joins the baseline after it was judged.
}
std::vector<AnomalyEvent> AnomalyDetector::evaluate(const Sample& sample) {
    last_success_ = sample.timestamp;
    first_failure_.reset();
    stale_reported_ = false;
    loss_reported_ = false;
    std::vector<AnomalyEvent> events;
    for (const auto& [metric, reading] : sample.readings) {
        check_threshold(sample, metric, reading, events);
        check_outlier(sample, metric, reading, events);
    }
    // Activity of every metric in this sample is recorded first, so a rule completed by several
    // metrics in one sample gives each of their events the diagnosis.
    for (AnomalyEvent& event : events) {
        if (event.metric && is_metric_event(event)) {
            event.diagnosis =
                diagnosis_.diagnose(sample.timestamp, *event.metric, direction_of(event));
        }
    }
    return events;
}
std::vector<AnomalyEvent> AnomalyDetector::record_failure(std::chrono::system_clock::time_point now,
                                                          int consecutive_failures) {
    if (!last_success_ && !first_failure_) {
        first_failure_ = now;  // Never succeeded: count the silence from the first failure.
    }
    const auto reference = last_success_ ? *last_success_ : *first_failure_;
    const auto silent_for = now - reference;
    std::vector<AnomalyEvent> events;
    const auto stale_after = config_.connection.poll_interval * kStaleAfterPollIntervals;
    if (!stale_reported_ && silent_for >= stale_after) {
        stale_reported_ = true;
        AnomalyEvent event = make_event(AnomalyKind::kStaleData, Severity::kWarning, now);
        event.message = "No successful read from " + config_.machine_id + " for " +
                        format_number(std::chrono::duration<double>(silent_for).count(), 1) +
                        " s (" + std::to_string(kStaleAfterPollIntervals) + " poll intervals of " +
                        std::to_string(config_.connection.poll_interval.count()) + " ms)";
        events.push_back(std::move(event));
    }
    if (!loss_reported_ && consecutive_failures > config_.connection.max_retries) {
        loss_reported_ = true;
        AnomalyEvent event = make_event(AnomalyKind::kCommunicationLoss, Severity::kCritical, now);
        event.message = "Communication lost with " + config_.machine_id + " after " +
                        std::to_string(consecutive_failures) + " consecutive failed polls";
        events.push_back(std::move(event));
    }
    return events;
}
std::optional<Baseline> AnomalyDetector::baseline(Metric metric) const {
    const auto found = metrics_.find(metric);
    if (found == metrics_.end() || found->second.stats.size() == 0) {
        return std::nullopt;
    }
    const RollingStats& stats = found->second.stats;
    return Baseline{stats.size(), stats.mean(), stats.stddev()};
}
}  // namespace machinaedge
