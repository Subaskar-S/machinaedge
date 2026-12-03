#include "machinaedge/anomaly_detector.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "detector_test_support.hpp"
namespace {
using namespace machinaedge;           // NOLINT(google-build-using-namespace)
using namespace machinaedge::testing;  // NOLINT(google-build-using-namespace)
using namespace std::chrono_literals;
// ------------------------------------------------------------------ thresholds
TEST(AnomalyDetectorThresholds, NormalSamplesProduceNoEvents) {
    DetectorHarness harness;
    for (int second = 0; second < 20; ++second) {
        EXPECT_TRUE(harness.feed(normal_sample(second)).empty());
    }
}
TEST(AnomalyDetectorThresholds, HighWarningLimitGivesAWarningEvent) {
    DetectorHarness harness;
    const auto events = harness.feed(normal_sample(0, {{Metric::kTemperature, good(76.0)}}));
    ASSERT_EQ(events.size(), 1U);
    const AnomalyEvent& event = events.front();
    EXPECT_EQ(event.kind, AnomalyKind::kThresholdHigh);
    EXPECT_EQ(event.severity, Severity::kWarning);
    EXPECT_EQ(event.metric, Metric::kTemperature);
    EXPECT_DOUBLE_EQ(event.value.value_or(0), 76.0);
    EXPECT_DOUBLE_EQ(event.threshold.value_or(0), 75.0);
    EXPECT_EQ(event.machine_id, "machine-01");
    EXPECT_EQ(event.timestamp, at_second(0));
    EXPECT_FALSE(event.event_id.empty());
    EXPECT_NE(event.message.find("temperature"), std::string::npos);
    EXPECT_NE(event.message.find("warning"), std::string::npos);
    EXPECT_FALSE(event.resolved_at.has_value());
}
TEST(AnomalyDetectorThresholds, HighCriticalLimitGivesACriticalEventWithTheCriticalLimit) {
    DetectorHarness harness;
    const auto events = harness.feed(normal_sample(0, {{Metric::kTemperature, good(90.0)}}));
    ASSERT_EQ(events.size(), 1U);
    EXPECT_EQ(events.front().severity, Severity::kCritical);
    EXPECT_DOUBLE_EQ(events.front().threshold.value_or(0), 85.0);
}
TEST(AnomalyDetectorThresholds, LowLimitsGiveThresholdLowEvents) {
    DetectorHarness harness;
    const auto warning = harness.feed(normal_sample(0, {{Metric::kPressure, good(3.4)}}));
    ASSERT_EQ(warning.size(), 1U);
    EXPECT_EQ(warning.front().kind, AnomalyKind::kThresholdLow);
    EXPECT_EQ(warning.front().severity, Severity::kWarning);
    EXPECT_DOUBLE_EQ(warning.front().threshold.value_or(0), 3.5);
    DetectorHarness other;
    const auto critical = other.feed(normal_sample(0, {{Metric::kMotorSpeed, good(1000.0)}}));
    ASSERT_EQ(critical.size(), 1U);
    EXPECT_EQ(critical.front().kind, AnomalyKind::kThresholdLow);
    EXPECT_EQ(critical.front().severity, Severity::kCritical);
    EXPECT_DOUBLE_EQ(critical.front().threshold.value_or(0), 1100.0);
}
TEST(AnomalyDetectorThresholds, AValueExactlyOnALimitIsNotBeyondIt) {
    DetectorHarness harness;
    EXPECT_TRUE(harness.feed(normal_sample(0, {{Metric::kTemperature, good(75.0)}})).empty());
    EXPECT_TRUE(harness.feed(normal_sample(1, {{Metric::kPressure, good(3.5)}})).empty());
    EXPECT_FALSE(harness.feed(normal_sample(2, {{Metric::kTemperature, good(75.001)}})).empty());
}
// On the critical limit itself the value is only beyond the warning limit.
TEST(AnomalyDetectorThresholds, AValueExactlyOnTheCriticalLimitIsOnlyAWarning) {
    DetectorHarness high;
    const auto above = high.feed(normal_sample(0, {{Metric::kTemperature, good(85.0)}}));
    ASSERT_EQ(above.size(), 1U);
    EXPECT_EQ(above.front().severity, Severity::kWarning);
    DetectorHarness low;
    const auto below = low.feed(normal_sample(0, {{Metric::kPressure, good(3.0)}}));
    ASSERT_EQ(below.size(), 1U);
    EXPECT_EQ(below.front().severity, Severity::kWarning);
}
TEST(AnomalyDetectorThresholds, MetricsWithoutLimitsNeverRaiseThresholdEvents) {
    DetectorHarness harness;  // voltage has no thresholds in the shipped config
    EXPECT_TRUE(harness.feed(normal_sample(0, {{Metric::kVoltage, good(299.0)}})).empty());
}
TEST(AnomalyDetectorThresholds, SeveralMetricsInOneSampleGiveOneEventEach) {
    DetectorHarness harness;
    const auto events = harness.feed(
        normal_sample(0, {{Metric::kTemperature, good(90.0)}, {Metric::kVibration, good(6.0)}}));
    EXPECT_EQ(events.size(), 2U);
    EXPECT_NE(events.at(0).event_id, events.at(1).event_id);
}
// A suspect value is stored, not clamped, and a reading far past a limit must not be hidden.
TEST(AnomalyDetectorThresholds, ASuspectValueIsStillCheckedAgainstLimitsAndSaysSo) {
    DetectorHarness harness;
    const auto events = harness.feed(normal_sample(0, {{Metric::kTemperature, suspect(200.0)}}));
    ASSERT_EQ(events.size(), 1U);
    EXPECT_EQ(events.front().severity, Severity::kCritical);
    EXPECT_DOUBLE_EQ(events.front().value.value_or(0), 200.0);  // never clamped
    EXPECT_NE(events.front().message.find("valid range"), std::string::npos);
}
// ---------------------------------------------------- excursion de-bouncing (5.4)
TEST(AnomalyDetectorExcursions, ALongExcursionGivesExactlyOneEvent) {
    DetectorHarness harness;
    std::size_t total = 0;
    for (int second = 0; second < 300; ++second) {
        total += harness.feed(normal_sample(second, {{Metric::kTemperature, good(80.0)}})).size();
    }
    EXPECT_EQ(total, 1U);
}
TEST(AnomalyDetectorExcursions, EscalationGivesOneMoreEventAndDeEscalationNone) {
    DetectorHarness harness;
    const auto warn = [&](int second, double value) {
        return harness.feed(normal_sample(second, {{Metric::kTemperature, good(value)}}));
    };
    EXPECT_EQ(warn(0, 80.0).size(), 1U);  // warning
    EXPECT_TRUE(warn(1, 82.0).empty());
    const auto escalated = warn(2, 90.0);  // critical
    ASSERT_EQ(escalated.size(), 1U);
    EXPECT_EQ(escalated.front().severity, Severity::kCritical);
    EXPECT_TRUE(warn(3, 80.0).empty());  // back to warning: same excursion
    EXPECT_TRUE(warn(4, 90.0).empty());  // critical again: already reported in this excursion
}
TEST(AnomalyDetectorExcursions, ReturningToNormalStartsANewExcursion) {
    DetectorHarness harness;
    const auto sample = [&](int second, double value) {
        return harness.feed(normal_sample(second, {{Metric::kTemperature, good(value)}}));
    };
    EXPECT_EQ(sample(0, 80.0).size(), 1U);
    EXPECT_TRUE(sample(1, 80.0).empty());
    EXPECT_TRUE(sample(2, 65.0).empty());   // normal
    EXPECT_EQ(sample(3, 80.0).size(), 1U);  // a second excursion
}
TEST(AnomalyDetectorExcursions, JumpingFromOneSideToTheOtherIsANewExcursion) {
    MachineConfig config = shipped_compressor_config();
    config.thresholds[Metric::kTemperature].warning_low = 40.0;
    config.thresholds[Metric::kTemperature].critical_low = 30.0;
    DetectorHarness harness(config);
    const auto high = harness.feed(normal_sample(0, {{Metric::kTemperature, good(90.0)}}));
    const auto low = harness.feed(normal_sample(1, {{Metric::kTemperature, good(35.0)}}));
    ASSERT_EQ(high.size(), 1U);
    ASSERT_EQ(low.size(), 1U);
    EXPECT_EQ(low.front().kind, AnomalyKind::kThresholdLow);
    EXPECT_EQ(low.front().severity, Severity::kWarning);
}
TEST(AnomalyDetectorExcursions, MetricsAreTrackedIndependently) {
    DetectorHarness harness;
    EXPECT_EQ(harness.feed(normal_sample(0, {{Metric::kTemperature, good(80.0)}})).size(), 1U);
    const auto second = harness.feed(
        normal_sample(1, {{Metric::kTemperature, good(80.0)}, {Metric::kVibration, good(6.0)}}));
    ASSERT_EQ(second.size(), 1U);  // only vibration is new
    EXPECT_EQ(second.front().metric, Metric::kVibration);
}
// -------------------------------------------------- rolling baseline and z-score (5.2)
/// Fill the baseline with temperatures alternating 64 and 66 (mean 65, deviation 1).
void fill_baseline(DetectorHarness& harness, std::size_t count, int first_second = 0) {
    for (std::size_t i = 0; i < count; ++i) {
        const double value = i % 2 == 0 ? 64.0 : 66.0;
        EXPECT_TRUE(harness
                        .feed(normal_sample(first_second + static_cast<int>(i),
                                            {{Metric::kTemperature, good(value)}}))
                        .empty());
    }
}
TEST(AnomalyDetectorOutliers, NoZScoreEventDuringWarmUp) {
    DetectorHarness harness(config_with_window(10));
    fill_baseline(harness, 9);  // one value short of a full window
    EXPECT_TRUE(harness.feed(normal_sample(9, {{Metric::kTemperature, good(72.0)}})).empty());
}
TEST(AnomalyDetectorOutliers, AValueFarFromAFullBaselineIsAStatisticalOutlier) {
    DetectorHarness harness(config_with_window(10));
    fill_baseline(harness, 10);
    const auto events = harness.feed(normal_sample(10, {{Metric::kTemperature, good(72.0)}}));
    ASSERT_EQ(events.size(), 1U);
    const AnomalyEvent& event = events.front();
    EXPECT_EQ(event.kind, AnomalyKind::kStatisticalOutlier);
    EXPECT_EQ(event.severity, Severity::kHigh);
    EXPECT_EQ(event.metric, Metric::kTemperature);
    EXPECT_NEAR(event.baseline_mean.value_or(0), 65.0, 1e-9);
    EXPECT_NEAR(event.baseline_stddev.value_or(0), 1.0, 1e-9);
    EXPECT_NEAR(event.z_score.value_or(0), 7.0, 1e-9);
    EXPECT_FALSE(event.threshold.has_value());
}
TEST(AnomalyDetectorOutliers, ALowValueGivesANegativeZScore) {
    DetectorHarness harness(config_with_window(10));
    fill_baseline(harness, 10);
    const auto events = harness.feed(normal_sample(10, {{Metric::kTemperature, good(58.0)}}));
    ASSERT_EQ(events.size(), 1U);
    EXPECT_LT(events.front().z_score.value_or(0), -3.0);
}
TEST(AnomalyDetectorOutliers, TheOutlierIsJudgedBeforeItJoinsTheBaseline) {
    DetectorHarness harness(config_with_window(10));
    fill_baseline(harness, 10);
    ASSERT_EQ(harness.feed(normal_sample(10, {{Metric::kTemperature, good(72.0)}})).size(), 1U);
    const auto baseline = harness.detector().baseline(Metric::kTemperature);
    ASSERT_TRUE(baseline.has_value());
    EXPECT_GT(baseline->mean, 65.0);  // it joined afterwards
}
TEST(AnomalyDetectorOutliers, AValueInsideTheThresholdZScoreIsNotAnOutlier) {
    DetectorHarness harness(config_with_window(10));
    fill_baseline(harness, 10);
    EXPECT_TRUE(harness.feed(normal_sample(10, {{Metric::kTemperature, good(67.5)}})).empty());
}
TEST(AnomalyDetectorOutliers, TheConfiguredZScoreThresholdDecides) {
    DetectorHarness strict(config_with_window(10, 1.5));
    fill_baseline(strict, 10);
    EXPECT_EQ(strict.feed(normal_sample(10, {{Metric::kTemperature, good(67.0)}})).size(), 1U);
    DetectorHarness lenient(config_with_window(10, 10.0));
    fill_baseline(lenient, 10);
    EXPECT_TRUE(lenient.feed(normal_sample(10, {{Metric::kTemperature, good(72.0)}})).empty());
}
TEST(AnomalyDetectorOutliers, AFlatBaselineCannotSupportAZScore) {
    DetectorHarness harness(config_with_window(10));
    for (int second = 0; second < 10; ++second) {
        EXPECT_TRUE(harness.feed(normal_sample(second)).empty());  // every metric constant
    }
    EXPECT_TRUE(harness.feed(normal_sample(10, {{Metric::kTemperature, good(66.0)}})).empty());
}
TEST(AnomalyDetectorOutliers, ARunOfOutliersIsOneEventAndANewRunIsAnotherEvent) {
    DetectorHarness harness(config_with_window(60));
    fill_baseline(harness, 60);
    int second = 60;
    std::size_t run = 0;
    for (int i = 0; i < 3; ++i) {  // three consecutive outliers
        run += of_kind(harness.feed(normal_sample(second++, {{Metric::kTemperature, good(70.0)}})),
                       AnomalyKind::kStatisticalOutlier)
                   .size();
    }
    EXPECT_EQ(run, 1U);
    fill_baseline(harness, 4, second);  // back inside the baseline: the run is over
    second += 4;
    const auto again = harness.feed(normal_sample(second, {{Metric::kTemperature, good(74.0)}}));
    EXPECT_EQ(of_kind(again, AnomalyKind::kStatisticalOutlier).size(), 1U);
}
TEST(AnomalyDetectorOutliers, ASuspectSampleNeitherJoinsTheBaselineNorIsScored) {
    DetectorHarness harness(config_with_window(10));
    fill_baseline(harness, 10);
    const auto events = harness.feed(normal_sample(10, {{Metric::kTemperature, suspect(400.0)}}));
    EXPECT_TRUE(of_kind(events, AnomalyKind::kStatisticalOutlier).empty());
    const auto baseline = harness.detector().baseline(Metric::kTemperature);
    ASSERT_TRUE(baseline.has_value());
    EXPECT_NEAR(baseline->mean, 65.0, 1e-9);
    EXPECT_NEAR(baseline->stddev, 1.0, 1e-9);
}
TEST(AnomalyDetectorOutliers, BaselineIsEmptyBeforeAnyGoodSample) {
    DetectorHarness harness;
    EXPECT_FALSE(harness.detector().baseline(Metric::kTemperature).has_value());
    (void)harness.feed(normal_sample(0, {{Metric::kTemperature, suspect(400.0)}}));
    EXPECT_FALSE(harness.detector().baseline(Metric::kTemperature).has_value());
}
// Property P3: whatever the sequence, suspect samples never change the baseline. A detector fed
// everything must end with exactly the baseline of a detector fed only the good samples.
TEST(AnomalyDetectorOutliers, P3_SuspectSamplesNeverChangeTheBaseline) {
    std::mt19937 engine(3);  // fixed seed: deterministic
    for (int round = 0; round < 40; ++round) {
        DetectorHarness everything(config_with_window(12));
        DetectorHarness good_only(config_with_window(12));
        const int length = std::uniform_int_distribution<int>(1, 80)(engine);
        for (int step = 0; step < length; ++step) {
            const double value =
                static_cast<double>(std::uniform_int_distribution<int>(0, 1000)(engine)) / 10.0;
            const bool is_suspect = std::uniform_int_distribution<int>(0, 2)(engine) == 0;
            (void)everything.feed(normal_sample(
                step, {{Metric::kTemperature, is_suspect ? suspect(value) : good(value)}}));
            if (!is_suspect) {
                (void)good_only.feed(normal_sample(step, {{Metric::kTemperature, good(value)}}));
            }
            const auto a = everything.detector().baseline(Metric::kTemperature);
            const auto b = good_only.detector().baseline(Metric::kTemperature);
            ASSERT_EQ(a.has_value(), b.has_value()) << "round " << round << " step " << step;
            if (a) {
                ASSERT_EQ(a->count, b->count);
                ASSERT_DOUBLE_EQ(a->mean, b->mean);
                ASSERT_DOUBLE_EQ(a->stddev, b->stddev);
            }
        }
    }
}
// ---------------------------------------------- tuning of the shipped configs (found on the demo)
// A 60-sample baseline underestimates the spread, so a z-score threshold of 3 raised about one
// false "unusual reading" per 80 samples on the simulator's normal operation (bounded noise, z up
// to 3.6). The shipped configs use 5. These tests keep that choice honest in both directions.
double uniform01(std::mt19937& engine) {
    return (static_cast<double>(engine()) + 0.5) /
           4294967296.0;  // portable, unlike std::normal_distribution
}
double bounded_noise(std::mt19937& engine) {  // N(0,1) clamped to +-3 sigma, like the simulator
    constexpr double kTwoPi = 6.283185307179586;
    const double normal =
        std::sqrt(-2.0 * std::log(uniform01(engine))) * std::cos(kTwoPi * uniform01(engine));
    return std::clamp(normal, -3.0, 3.0);
}
std::size_t count_outliers(const MachineConfig& config, std::mt19937& engine, int samples,
                           double step_from, double step_size) {
    DetectorHarness harness(config);
    std::size_t outliers = 0;
    for (int i = 0; i < samples; ++i) {
        const double shift = i >= step_from ? step_size : 0.0;
        const auto events = harness.feed(normal_sample(
            i, {{Metric::kTemperature, good(65.0 + (0.3 * bounded_noise(engine)) + shift)},
                {Metric::kVibration, good(2.0 + (0.05 * bounded_noise(engine)))},
                {Metric::kPressure, good(4.5 + (0.03 * bounded_noise(engine)))},
                {Metric::kMotorSpeed, good(1450.0 + (10.0 * bounded_noise(engine)))}}));
        outliers += of_kind(events, AnomalyKind::kStatisticalOutlier).size();
    }
    return outliers;
}
TEST(AnomalyDetectorTuning, TheShippedConfigsRaiseNoFalseOutliersOnNormalNoise) {
    for (const char* file : {"machine-01.json", "legacy-press-02.json"}) {
        auto parsed = load_machine_config_file(repo_path(std::string("config/machines/") + file));
        ASSERT_TRUE(parsed.ok()) << file;
        std::mt19937 engine(2026);
        EXPECT_EQ(count_outliers(*parsed.config, engine, 60000, 1e9, 0.0), 0U) << file;
    }
}
TEST(AnomalyDetectorTuning, AThresholdOfThreeWouldHaveRaisedFalseOutliersOnTheSameNoise) {
    MachineConfig config = shipped_compressor_config();
    config.anomaly.z_score_threshold = 3.0;
    std::mt19937 engine(2026);
    EXPECT_GT(count_outliers(config, engine, 60000, 1e9, 0.0), 100U);
}
TEST(AnomalyDetectorTuning, ARealStepChangeIsStillDetected) {
    MachineConfig config = shipped_compressor_config();
    config.thresholds.clear();  // no limits: only the statistical detector can notice this
    std::mt19937 engine(7);
    // A 2.5 degree step is about 8 sigma of the temperature noise.
    EXPECT_GE(count_outliers(config, engine, 200, 100, 2.5), 1U);
}
// ------------------------------------------------------- severity and events (P4, P5)
Severity severity_for_single_value(Metric metric, double value) {
    DetectorHarness harness;
    const auto events = harness.feed(normal_sample(0, {{metric, good(value)}}));
    const auto thresholds = of_kind(events, AnomalyKind::kThresholdHigh).size() +
                            of_kind(events, AnomalyKind::kThresholdLow).size();
    EXPECT_EQ(thresholds, 1U) << metric_name(metric) << " " << value;
    for (const AnomalyEvent& event : events) {
        if (is_threshold(event)) {
            return event.severity;
        }
    }
    return Severity::kWarning;
}
// Property P4: the further a value moves beyond a limit in one direction, the severity never
// drops. Checked on random pairs for every limit pair of the shipped config.
TEST(AnomalyDetectorProperties, P4_SeverityNeverDecreasesAsAValueMovesFurtherBeyondALimit) {
    std::mt19937 engine(4);
    const auto uniform = [&engine](double low, double high) {
        const auto steps = std::uniform_int_distribution<int>(0, 10000)(engine);
        return low + ((high - low) * static_cast<double>(steps) / 10000.0);
    };
    struct Case {
        Metric metric;
        double outer;  ///< Far end of the range beyond the warning limit.
        double warning;
        bool high;
    };
    const std::vector<Case> cases{{Metric::kTemperature, 140.0, 75.0, true},
                                  {Metric::kVibration, 40.0, 5.0, true},
                                  {Metric::kCurrent, 90.0, 10.0, true},
                                  {Metric::kPressure, 0.0, 3.5, false},
                                  {Metric::kMotorSpeed, 0.0, 1300.0, false}};
    for (const Case& test_case : cases) {
        for (int round = 0; round < 60; ++round) {
            // Two distinct values beyond the warning limit; `far` is further out than `near`.
            const double a = uniform(test_case.warning, test_case.outer);
            const double b = uniform(test_case.warning, test_case.outer);
            const bool a_further = test_case.high ? a > b : a < b;
            const double near_value = a_further ? b : a;
            const double far_value = a_further ? a : b;
            if (near_value == test_case.warning || far_value == test_case.warning) {
                continue;  // exactly on the limit is not beyond it
            }
            ASSERT_GE(static_cast<int>(severity_for_single_value(test_case.metric, far_value)),
                      static_cast<int>(severity_for_single_value(test_case.metric, near_value)))
                << metric_name(test_case.metric) << " near " << near_value << " far " << far_value;
        }
    }
}
// Property P5: any sequence that stays beyond the same limit emits at most one event, and a
// sequence that wanders between the two levels of that side emits at most two (warning, then
// critical), however long it is.
TEST(AnomalyDetectorProperties, P5_AnExcursionNeverEmitsMoreEventsThanItHasSeverityLevels) {
    std::mt19937 engine(5);
    for (int round = 0; round < 200; ++round) {
        const int length = std::uniform_int_distribution<int>(1, 300)(engine);
        // Constant excursion: one fixed value beyond a limit.
        const double constant =
            75.5 + (static_cast<double>(std::uniform_int_distribution<int>(0, 600)(engine)) / 10.0);
        DetectorHarness constant_run;
        std::size_t constant_events = 0;
        for (int step = 0; step < length; ++step) {
            constant_events +=
                constant_run.feed(normal_sample(step, {{Metric::kTemperature, good(constant)}}))
                    .size();
        }
        ASSERT_EQ(constant_events, 1U) << "round " << round << " value " << constant;
        // Wandering excursion: every value beyond the warning limit, severity varies.
        DetectorHarness wandering;
        std::size_t wandering_events = 0;
        for (int step = 0; step < length; ++step) {
            const double value =
                75.5 +
                (static_cast<double>(std::uniform_int_distribution<int>(0, 600)(engine)) / 10.0);
            wandering_events +=
                wandering.feed(normal_sample(step, {{Metric::kTemperature, good(value)}})).size();
        }
        ASSERT_LE(wandering_events, 2U) << "round " << round;
        ASSERT_GE(wandering_events, 1U);
    }
}
// ----------------------------------------------- stale data and communication loss (5.5)
TEST(AnomalyDetectorLinkEvents, StaleDataAfterThreePollIntervalsWithoutAGoodRead) {
    DetectorHarness harness;  // poll interval 1000 ms, max_retries 3
    (void)harness.feed(normal_sample(0));
    auto& detector = harness.detector();
    EXPECT_TRUE(detector.record_failure(at_second(0) + 1000ms, 1).empty());
    EXPECT_TRUE(detector.record_failure(at_second(0) + 2999ms, 2).empty());
    const auto stale = detector.record_failure(at_second(0) + 3000ms, 3);
    ASSERT_EQ(stale.size(), 1U);
    EXPECT_EQ(stale.front().kind, AnomalyKind::kStaleData);
    EXPECT_EQ(stale.front().severity, Severity::kWarning);
    EXPECT_FALSE(stale.front().metric.has_value());
    EXPECT_EQ(stale.front().timestamp, at_second(0) + 3000ms);
    EXPECT_TRUE(serialize_anomaly("gateway-01", stale.front()).ok());
}
TEST(AnomalyDetectorLinkEvents, CommunicationLossOnlyWhenFailuresExceedTheRetryLimit) {
    DetectorHarness harness;
    (void)harness.feed(normal_sample(0));
    auto& detector = harness.detector();
    EXPECT_TRUE(
        of_kind(detector.record_failure(at_second(1), 3), AnomalyKind::kCommunicationLoss).empty());
    const auto lost = detector.record_failure(at_second(2), 4);
    const auto loss = of_kind(lost, AnomalyKind::kCommunicationLoss);
    ASSERT_EQ(loss.size(), 1U);
    EXPECT_EQ(loss.front().severity, Severity::kCritical);
    EXPECT_FALSE(loss.front().metric.has_value());
    EXPECT_TRUE(serialize_anomaly("gateway-01", loss.front()).ok());
}
TEST(AnomalyDetectorLinkEvents, EachOutageIsReportedOnce) {
    DetectorHarness harness;
    (void)harness.feed(normal_sample(0));
    auto& detector = harness.detector();
    std::size_t stale = 0;
    std::size_t loss = 0;
    for (int failure = 1; failure <= 50; ++failure) {
        const auto events = detector.record_failure(at_second(failure), failure);
        stale += of_kind(events, AnomalyKind::kStaleData).size();
        loss += of_kind(events, AnomalyKind::kCommunicationLoss).size();
    }
    EXPECT_EQ(stale, 1U);
    EXPECT_EQ(loss, 1U);
}
TEST(AnomalyDetectorLinkEvents, ASuccessfulPollRearmsBothEvents) {
    DetectorHarness harness;
    (void)harness.feed(normal_sample(0));
    auto& detector = harness.detector();
    EXPECT_EQ(detector.record_failure(at_second(10), 10).size(), 2U);
    (void)harness.feed(normal_sample(11));
    EXPECT_TRUE(detector.record_failure(at_second(12), 1).empty());
    EXPECT_EQ(detector.record_failure(at_second(30), 9).size(), 2U);
}
TEST(AnomalyDetectorLinkEvents, WithoutAnyEarlierSuccessSilenceCountsFromTheFirstFailure) {
    DetectorHarness harness;
    auto& detector = harness.detector();
    EXPECT_TRUE(detector.record_failure(at_second(100), 1).empty());
    EXPECT_TRUE(detector.record_failure(at_second(102), 2).empty());
    const auto events = detector.record_failure(at_second(103), 3);
    EXPECT_EQ(of_kind(events, AnomalyKind::kStaleData).size(), 1U);
}
TEST(AnomalyDetectorLinkEvents, TheStaleLimitFollowsThePollInterval) {
    MachineConfig config = shipped_compressor_config();
    config.connection.poll_interval = 5000ms;
    DetectorHarness harness(config);
    (void)harness.feed(normal_sample(0));
    EXPECT_TRUE(harness.detector().record_failure(at_second(14), 1).empty());
    EXPECT_EQ(harness.detector().record_failure(at_second(15), 2).size(), 1U);
}
TEST(AnomalyDetectorLinkEvents, ZeroRetriesMeansTheFirstFailureIsACommunicationLoss) {
    MachineConfig config = shipped_compressor_config();
    config.connection.max_retries = 0;
    DetectorHarness harness(config);
    (void)harness.feed(normal_sample(0));
    EXPECT_EQ(harness.detector().record_failure(at_second(1), 1).size(), 1U);
}
TEST(AnomalyDetectorLinkEvents, EventIdsAreUnique) {
    DetectorHarness harness;
    std::vector<std::string> ids;
    for (int round = 0; round < 5; ++round) {
        (void)harness.feed(normal_sample(round * 100));
        for (const auto& event :
             harness.detector().record_failure(at_second((round * 100) + 50), 9)) {
            ids.push_back(event.event_id);
        }
        for (const auto& event : harness.feed(
                 normal_sample((round * 100) + 60, {{Metric::kTemperature, good(90.0)}}))) {
            ids.push_back(event.event_id);
        }
        (void)harness.feed(normal_sample((round * 100) + 70));  // back to normal
    }
    std::ranges::sort(ids);
    EXPECT_EQ(std::ranges::adjacent_find(ids), ids.end());
    EXPECT_GE(ids.size(), 10U);
}
}  // namespace
