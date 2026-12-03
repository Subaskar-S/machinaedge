#include "machinaedge/diagnosis_engine.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <random>
#include <string>
#include <vector>

#include "detector_test_support.hpp"
namespace {
using namespace machinaedge;           // NOLINT(google-build-using-namespace)
using namespace machinaedge::testing;  // NOLINT(google-build-using-namespace)
const AnomalyEvent* event_for(const std::vector<AnomalyEvent>& events, Metric metric) {
    const auto found = std::ranges::find_if(
        events, [metric](const AnomalyEvent& event) { return event.metric == metric; });
    return found == events.end() ? nullptr : &*found;
}
// ------------------------------------------------------------ DiagnosisEngine alone
DiagnosisRule two_condition_rule() {
    DiagnosisRule rule;
    rule.id = "overheating";
    rule.likely_cause = "Cooling failure";
    rule.recommended_inspection = "Check airflow";
    rule.window = std::chrono::seconds{30};
    rule.conditions = {{Metric::kTemperature, Direction::kHigh},
                       {Metric::kCurrent, Direction::kHigh}};
    return rule;
}
TEST(DiagnosisEngine, MatchesOnlyWhenEveryConditionIsActive) {
    DiagnosisEngine engine({two_condition_rule()});
    engine.note_activity(Metric::kTemperature, Direction::kHigh, at_second(0), 80.0);
    EXPECT_FALSE(engine.diagnose(at_second(0), Metric::kTemperature, Direction::kHigh));
    engine.note_activity(Metric::kCurrent, Direction::kHigh, at_second(5), 11.0);
    const auto diagnosis = engine.diagnose(at_second(5), Metric::kCurrent, Direction::kHigh);
    ASSERT_TRUE(diagnosis.has_value());
    EXPECT_EQ(diagnosis->rule_id, "overheating");
    EXPECT_EQ(diagnosis->likely_cause, "Cooling failure");
    EXPECT_EQ(diagnosis->recommended_inspection, "Check airflow");
    ASSERT_EQ(diagnosis->evidence.size(), 2U);
    EXPECT_EQ(diagnosis->evidence.at(0), "temperature high: 80.00 celsius");
    EXPECT_EQ(diagnosis->evidence.at(1), "current high: 11.00 ampere");
}
TEST(DiagnosisEngine, ADirectionMustMatchTheCondition) {
    DiagnosisEngine engine({two_condition_rule()});
    engine.note_activity(Metric::kTemperature, Direction::kLow, at_second(0), 10.0);
    engine.note_activity(Metric::kCurrent, Direction::kHigh, at_second(0), 11.0);
    EXPECT_FALSE(engine.diagnose(at_second(0), Metric::kCurrent, Direction::kHigh));
}
TEST(DiagnosisEngine, ActivityOlderThanTheRuleWindowDoesNotCount) {
    DiagnosisEngine engine({two_condition_rule()});
    engine.note_activity(Metric::kTemperature, Direction::kHigh, at_second(0), 80.0);
    engine.note_activity(Metric::kCurrent, Direction::kHigh, at_second(30), 11.0);
    EXPECT_TRUE(
        engine.diagnose(at_second(30), Metric::kCurrent, Direction::kHigh));  // 30 s: inside
    engine.note_activity(Metric::kCurrent, Direction::kHigh, at_second(31), 11.0);
    EXPECT_FALSE(engine.diagnose(at_second(31), Metric::kCurrent, Direction::kHigh));  // 31 s
}
TEST(DiagnosisEngine, AnEventOutsideTheRuleGetsNoDiagnosis) {
    DiagnosisEngine engine({two_condition_rule()});
    engine.note_activity(Metric::kTemperature, Direction::kHigh, at_second(0), 80.0);
    engine.note_activity(Metric::kCurrent, Direction::kHigh, at_second(0), 11.0);
    EXPECT_FALSE(engine.diagnose(at_second(0), Metric::kVibration, Direction::kHigh));
}
TEST(DiagnosisEngine, TheMostSpecificMatchingRuleWins) {
    DiagnosisRule broad = two_condition_rule();
    broad.id = "broad";
    DiagnosisRule narrow = two_condition_rule();
    narrow.id = "narrow";
    narrow.conditions.push_back({Metric::kVibration, Direction::kHigh});
    DiagnosisEngine engine({broad, narrow});
    for (const Metric metric : {Metric::kTemperature, Metric::kCurrent, Metric::kVibration}) {
        engine.note_activity(metric, Direction::kHigh, at_second(0), 1.0);
    }
    EXPECT_EQ(engine.diagnose(at_second(0), Metric::kCurrent, Direction::kHigh)->rule_id, "narrow");
}
TEST(DiagnosisEngine, EqualRulesResolveToTheFirstInTheConfig) {
    DiagnosisRule first = two_condition_rule();
    first.id = "first_rule";
    DiagnosisRule second = two_condition_rule();
    second.id = "second_rule";
    DiagnosisEngine engine({first, second});
    engine.note_activity(Metric::kTemperature, Direction::kHigh, at_second(0), 1.0);
    engine.note_activity(Metric::kCurrent, Direction::kHigh, at_second(0), 1.0);
    EXPECT_EQ(engine.diagnose(at_second(0), Metric::kCurrent, Direction::kHigh)->rule_id,
              "first_rule");
}
TEST(DiagnosisEngine, ARuleWithoutConditionsNeverMatches) {
    DiagnosisRule empty = two_condition_rule();
    empty.conditions.clear();
    DiagnosisEngine engine({empty});
    engine.note_activity(Metric::kTemperature, Direction::kHigh, at_second(0), 80.0);
    EXPECT_FALSE(engine.diagnose(at_second(0), Metric::kTemperature, Direction::kHigh));
}
TEST(DiagnosisEngine, NoRulesMeansNoDiagnosis) {
    DiagnosisEngine engine({});
    engine.note_activity(Metric::kTemperature, Direction::kHigh, at_second(0), 80.0);
    EXPECT_FALSE(engine.diagnose(at_second(0), Metric::kTemperature, Direction::kHigh));
}
// ------------------------------------------------------- inside the detector (5A.1 to 5A.5)
TEST(AnomalyDetectorDiagnosis, BearingWearIsDiagnosedWhenTheThirdSymptomAppears) {
    DetectorHarness harness;
    const auto vibration = harness.feed(normal_sample(0, {{Metric::kVibration, good(6.0)}}));
    const auto temperature = harness.feed(
        normal_sample(5, {{Metric::kVibration, good(6.0)}, {Metric::kTemperature, good(80.0)}}));
    EXPECT_FALSE(vibration.front().diagnosis.has_value());
    EXPECT_TRUE(temperature.empty() || !temperature.front().diagnosis.has_value());
    const auto speed = harness.feed(normal_sample(10, {{Metric::kVibration, good(6.0)},
                                                       {Metric::kTemperature, good(80.0)},
                                                       {Metric::kMotorSpeed, good(1200.0)}}));
    ASSERT_EQ(speed.size(), 1U);
    ASSERT_TRUE(speed.front().diagnosis.has_value());
    const Diagnosis& diagnosis = *speed.front().diagnosis;
    EXPECT_EQ(diagnosis.rule_id, "bearing_wear");
    EXPECT_EQ(diagnosis.likely_cause, "Motor bearing wear suspected");
    ASSERT_EQ(diagnosis.evidence.size(), 3U);
    EXPECT_EQ(diagnosis.evidence.at(0), "vibration high: 6.00 mm/s");
    EXPECT_EQ(diagnosis.evidence.at(1), "temperature high: 80.00 celsius");
    EXPECT_EQ(diagnosis.evidence.at(2), "motor_speed low: 1200.00 rpm");
}
TEST(AnomalyDetectorDiagnosis, SymptomsInOneSampleGiveEveryInvolvedEventTheDiagnosis) {
    DetectorHarness harness;
    const auto events = harness.feed(normal_sample(0, {{Metric::kVibration, good(6.0)},
                                                       {Metric::kTemperature, good(80.0)},
                                                       {Metric::kMotorSpeed, good(1200.0)}}));
    ASSERT_EQ(events.size(), 3U);
    for (const AnomalyEvent& event : events) {
        ASSERT_TRUE(event.diagnosis.has_value()) << metric_name(*event.metric);
        EXPECT_EQ(event.diagnosis->rule_id, "bearing_wear");
    }
}
TEST(AnomalyDetectorDiagnosis, PressureLossRuleUsesPressureAndCurrent) {
    DetectorHarness harness;
    const auto events = harness.feed(
        normal_sample(0, {{Metric::kPressure, good(3.2)}, {Metric::kCurrent, good(11.0)}}));
    ASSERT_EQ(events.size(), 2U);
    for (const AnomalyEvent& event : events) {
        ASSERT_TRUE(event.diagnosis.has_value());
        EXPECT_EQ(event.diagnosis->rule_id, "pressure_loss");
    }
}
TEST(AnomalyDetectorDiagnosis, OneSymptomAloneHasNoDiagnosis) {
    DetectorHarness harness;
    const auto events = harness.feed(normal_sample(0, {{Metric::kTemperature, good(90.0)}}));
    ASSERT_EQ(events.size(), 1U);
    EXPECT_FALSE(events.front().diagnosis.has_value());  // never invented (5A.3)
}
TEST(AnomalyDetectorDiagnosis, SymptomsTooFarApartHaveNoDiagnosis) {
    DetectorHarness harness;
    (void)harness.feed(normal_sample(0, {{Metric::kVibration, good(6.0)}}));
    (void)harness.feed(normal_sample(1));  // vibration back to normal
    (void)harness.feed(normal_sample(20, {{Metric::kTemperature, good(80.0)}}));
    (void)harness.feed(normal_sample(21));
    const auto speed = harness.feed(normal_sample(40, {{Metric::kMotorSpeed, good(1200.0)}}));
    ASSERT_EQ(speed.size(), 1U);
    EXPECT_FALSE(speed.front().diagnosis.has_value());  // vibration was 40 s ago, window 30 s
}
TEST(AnomalyDetectorDiagnosis, AnOngoingExcursionKeepsItsConditionActive) {
    DetectorHarness harness;
    for (int second = 0; second <= 100; ++second) {
        std::map<Metric, MetricReading> changes{{Metric::kVibration, good(6.0)}};
        if (second >= 50) {
            changes[Metric::kTemperature] = good(80.0);
        }
        if (second >= 60) {
            changes[Metric::kMotorSpeed] = good(1200.0);
        }
        const auto events = harness.feed(normal_sample(second, changes));
        if (second == 60) {
            ASSERT_EQ(events.size(), 1U);
            ASSERT_TRUE(events.front().diagnosis.has_value());
            EXPECT_EQ(events.front().diagnosis->rule_id, "bearing_wear");
        }
    }
}
TEST(AnomalyDetectorDiagnosis, TheMoreSpecificRuleIsChosenWhenSeveralMatch) {
    DetectorHarness harness;  // bearing_wear (3 conditions) and overheating (2) both match
    const auto events = harness.feed(normal_sample(0, {{Metric::kVibration, good(6.0)},
                                                       {Metric::kTemperature, good(80.0)},
                                                       {Metric::kMotorSpeed, good(1200.0)},
                                                       {Metric::kCurrent, good(11.0)}}));
    const AnomalyEvent* temperature = event_for(events, Metric::kTemperature);
    ASSERT_NE(temperature, nullptr);
    ASSERT_TRUE(temperature->diagnosis.has_value());
    EXPECT_EQ(temperature->diagnosis->rule_id, "bearing_wear");
    const AnomalyEvent* current = event_for(events, Metric::kCurrent);
    ASSERT_NE(current, nullptr);
    ASSERT_TRUE(current->diagnosis.has_value());
    EXPECT_EQ(current->diagnosis->rule_id, "overheating");  // bearing_wear does not involve current
}
TEST(AnomalyDetectorDiagnosis, ConfigWithoutRulesNeverDiagnoses) {
    MachineConfig config = shipped_compressor_config();
    config.diagnosis_rules.clear();
    DetectorHarness harness(config);
    const auto events = harness.feed(normal_sample(0, {{Metric::kVibration, good(6.0)},
                                                       {Metric::kTemperature, good(80.0)},
                                                       {Metric::kMotorSpeed, good(1200.0)}}));
    ASSERT_EQ(events.size(), 3U);
    for (const AnomalyEvent& event : events) {
        EXPECT_FALSE(event.diagnosis.has_value());
    }
}
TEST(AnomalyDetectorDiagnosis, LinkEventsNeverCarryADiagnosis) {
    DetectorHarness harness;
    (void)harness.feed(normal_sample(0, {{Metric::kVibration, good(6.0)},
                                         {Metric::kTemperature, good(80.0)},
                                         {Metric::kMotorSpeed, good(1200.0)}}));
    for (const AnomalyEvent& event : harness.detector().record_failure(at_second(10), 9)) {
        EXPECT_FALSE(event.diagnosis.has_value());
    }
}
TEST(AnomalyDetectorDiagnosis, AStatisticalOutlierCountsAsASymptom) {
    DetectorHarness harness(config_with_window(10));
    for (int i = 0; i < 10; ++i) {
        (void)harness.feed(
            normal_sample(i, {{Metric::kTemperature, good(i % 2 == 0 ? 64.0 : 66.0)}}));
    }
    // Temperature 72 is below every limit but 7 deviations from its baseline; current is over.
    const auto events = harness.feed(
        normal_sample(10, {{Metric::kTemperature, good(72.0)}, {Metric::kCurrent, good(11.0)}}));
    const AnomalyEvent* current = event_for(events, Metric::kCurrent);
    ASSERT_NE(current, nullptr);
    ASSERT_TRUE(current->diagnosis.has_value());
    EXPECT_EQ(current->diagnosis->rule_id, "overheating");
}
// Property P8: a diagnosis is attached if and only if every condition of its rule was anomalous
// within the rule window, judged by an oracle that does not share code with the detector.
TEST(AnomalyDetectorDiagnosis, P8_ADiagnosisIsAttachedExactlyWhenEveryConditionIsActive) {
    struct Seen {
        int second;
        Metric metric;
        double value;
    };
    const MachineConfig base = shipped_compressor_config();
    const auto beyond = [&base](Metric metric, Direction direction, double value) {
        const auto found = base.thresholds.find(metric);
        if (found == base.thresholds.end()) {
            return false;
        }
        const Thresholds& limits = found->second;
        return direction == Direction::kHigh ? (limits.warning_high && value > *limits.warning_high)
                                             : (limits.warning_low && value < *limits.warning_low);
    };
    std::mt19937 engine(8);  // fixed seed: deterministic
    std::size_t with_diagnosis = 0;
    std::size_t without_diagnosis = 0;
    for (int round = 0; round < 60; ++round) {
        MachineConfig config = base;
        config.anomaly.z_score_threshold = 1e9;  // only thresholds drive this property
        DetectorHarness harness(config);
        std::vector<Seen> history;
        int second = 0;
        for (int step = 0; step < 150; ++step) {
            second += std::uniform_int_distribution<int>(1, 20)(engine);
            std::map<Metric, MetricReading> changes;
            const auto roll = [&engine]() {
                return std::uniform_int_distribution<int>(0, 5)(engine);
            };
            if (roll() == 0) {
                changes[Metric::kVibration] = good(6.0);
            }
            if (roll() == 0) {
                changes[Metric::kTemperature] = good(80.0);
            }
            if (roll() == 0) {
                changes[Metric::kMotorSpeed] = good(1200.0);
            }
            if (roll() == 0) {
                changes[Metric::kPressure] = good(3.2);
            }
            if (roll() == 0) {
                changes[Metric::kCurrent] = good(11.0);
            }
            const Sample sample = normal_sample(second, changes);
            for (const auto& [metric, reading] : sample.readings) {
                history.push_back({second, metric, reading.value});
            }
            for (const AnomalyEvent& event : harness.feed(sample)) {
                ASSERT_TRUE(is_threshold(event));
                const Direction direction =
                    event.kind == AnomalyKind::kThresholdHigh ? Direction::kHigh : Direction::kLow;
                const DiagnosisRule* expected = nullptr;
                for (const DiagnosisRule& rule : base.diagnosis_rules) {
                    const bool involves = std::ranges::any_of(
                        rule.conditions, [&](const DiagnosisCondition& condition) {
                            return condition.metric == *event.metric &&
                                   condition.direction == direction;
                        });
                    const bool all_active = std::ranges::all_of(
                        rule.conditions, [&](const DiagnosisCondition& condition) {
                            return std::ranges::any_of(history, [&](const Seen& seen) {
                                return seen.metric == condition.metric &&
                                       std::abs(second - seen.second) <= rule.window.count() &&
                                       beyond(seen.metric, condition.direction, seen.value);
                            });
                        });
                    if (involves && all_active &&
                        (expected == nullptr ||
                         rule.conditions.size() > expected->conditions.size())) {
                        expected = &rule;
                    }
                }
                ASSERT_EQ(event.diagnosis.has_value(), expected != nullptr)
                    << "round " << round << " second " << second << " " << event.message;
                if (expected != nullptr) {
                    EXPECT_EQ(event.diagnosis->rule_id, expected->id);
                    EXPECT_EQ(event.diagnosis->evidence.size(), expected->conditions.size());
                    ++with_diagnosis;
                } else {
                    ++without_diagnosis;
                }
            }
        }
    }
    // The property is only meaningful if both outcomes were really exercised.
    EXPECT_GT(with_diagnosis, 20U);
    EXPECT_GT(without_diagnosis, 20U);
}
}  // namespace
