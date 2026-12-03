#include "machinaedge/messages.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

#include "test_support.hpp"

namespace {

using machinaedge::AnomalyEvent;
using machinaedge::AnomalyKind;
using machinaedge::Metric;
using machinaedge::Quality;
using machinaedge::Sample;
using machinaedge::Severity;
using machinaedge::TelemetryEnvelope;
using machinaedge::testing::read_json;
using machinaedge::testing::repo_path;
using Json = nlohmann::json;

constexpr const char* kMessageId = "6f1c2a52-8d3e-4b7a-9c11-0a1b2c3d4e01";
constexpr const char* kEventId = "0b9d4e0a-1c2d-4e3f-8a4b-5c6d7e8f9a01";

Sample normal_sample() {
    Sample sample;
    sample.machine_id = "machine-01";
    sample.timestamp =
        std::chrono::system_clock::time_point{std::chrono::milliseconds{1796380200250LL}};
    sample.readings[Metric::kTemperature] = {65.2, Quality::kGood};
    sample.readings[Metric::kVibration] = {2.1, Quality::kGood};
    sample.readings[Metric::kPressure] = {4.5, Quality::kGood};
    sample.readings[Metric::kMotorSpeed] = {1450.0, Quality::kGood};
    return sample;
}

AnomalyEvent threshold_event() {
    AnomalyEvent event;
    event.event_id = kEventId;
    event.machine_id = "machine-01";
    event.timestamp =
        std::chrono::system_clock::time_point{std::chrono::milliseconds{1796380210000LL}};
    event.kind = AnomalyKind::kThresholdHigh;
    event.severity = Severity::kCritical;
    event.metric = Metric::kTemperature;
    event.value = 95.0;
    event.threshold = 85.0;
    event.message = "Temperature 95.0 C exceeds critical limit 85.0 C";
    return event;
}

// JSON has one number type: 1450 and 1450.0 are equal for every consumer, so compare numbers by
// value.
bool same_document(const Json& a, const Json& b) {
    if (a.is_number() && b.is_number()) {
        return a.get<double>() == b.get<double>();
    }
    if (a.type() != b.type() || a.size() != b.size()) {
        return false;
    }
    if (a.is_object()) {
        return std::ranges::all_of(a.items(), [&b](const auto& entry) {
            return b.contains(entry.key()) && same_document(entry.value(), b.at(entry.key()));
        });
    }
    if (a.is_array()) {
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (!same_document(a.at(i), b.at(i))) {
                return false;
            }
        }
        return true;
    }
    return a == b;
}

Json parse(const machinaedge::Serialised& result) {
    EXPECT_TRUE(result.ok()) << (result.ok() ? "" : result.error().message);
    return result.ok() ? Json::parse(result.value()) : Json{};
}

// Same shape: identical keys at every level, ignoring values and ignoring optional object members
// that only one side has when `ignore_missing` lists them.
void expect_same_shape(const Json& actual, const Json& expected, const std::string& path = "") {
    // JSON has one number type: 1450 and 1450.0 have the same shape.
    if (!(actual.is_number() && expected.is_number())) {
        ASSERT_EQ(actual.type(), expected.type()) << path;
    }
    if (expected.is_object()) {
        for (const auto& [key, value] : expected.items()) {
            ASSERT_TRUE(actual.contains(key)) << path << "." << key << " is missing";
            expect_same_shape(actual.at(key), value, path + std::string(".").append(key));
        }
        for (const auto& [key, value] : actual.items()) {
            EXPECT_TRUE(expected.contains(key))
                << path << "." << key << " is not in the contract example";
        }
    }
}

// ---------------------------------------------------------------- telemetry

TEST(Messages, TelemetryMatchesTheContractExampleExactly) {
    const Json produced =
        parse(machinaedge::serialize_telemetry({kMessageId, "gateway-01", 1042}, normal_sample()));
    const Json example = read_json(repo_path("contracts/examples/valid/telemetry.normal.json"));
    EXPECT_TRUE(same_document(produced, example)) << produced.dump() << "\n" << example.dump();
}

TEST(Messages, TelemetryWithOptionalMetricsAndSuspectQualityHasTheContractShape) {
    Sample sample = normal_sample();
    sample.readings[Metric::kCurrent] = {8.4, Quality::kGood};
    sample.readings[Metric::kVoltage] = {230.0, Quality::kGood};
    sample.readings[Metric::kTemperature] = {131.7, Quality::kSuspect};
    const Json produced =
        parse(machinaedge::serialize_telemetry({kMessageId, "gateway-01", 0}, sample));
    expect_same_shape(produced, read_json(repo_path(
                                    "contracts/examples/valid/telemetry.full-with-suspect.json")));
    EXPECT_EQ(produced.at("metrics").at("temperature").at("quality"), "suspect");
    EXPECT_DOUBLE_EQ(produced.at("metrics").at("temperature").at("value").get<double>(),
                     131.7);  // never clamped
    EXPECT_EQ(produced.at("metrics").at("voltage").at("unit"), "volt");
}

TEST(Messages, TelemetryRejectsEverythingTheContractForbids) {
    const TelemetryEnvelope envelope{kMessageId, "gateway-01", 1};
    Sample missing = normal_sample();
    missing.readings.erase(Metric::kMotorSpeed);
    EXPECT_FALSE(machinaedge::serialize_telemetry(envelope, missing).ok());

    Sample not_finite = normal_sample();
    not_finite.readings[Metric::kPressure].value = std::numeric_limits<double>::quiet_NaN();
    EXPECT_FALSE(machinaedge::serialize_telemetry(envelope, not_finite).ok());
    not_finite.readings[Metric::kPressure].value = std::numeric_limits<double>::infinity();
    EXPECT_FALSE(machinaedge::serialize_telemetry(envelope, not_finite).ok());

    EXPECT_FALSE(
        machinaedge::serialize_telemetry({"not-a-uuid", "gateway-01", 1}, normal_sample()).ok());
    EXPECT_FALSE(
        machinaedge::serialize_telemetry({kMessageId, "Gateway_01", 1}, normal_sample()).ok());
    Sample bad_machine = normal_sample();
    bad_machine.machine_id = "Machine 01";
    EXPECT_FALSE(machinaedge::serialize_telemetry(envelope, bad_machine).ok());
}

// ---------------------------------------------------------------- anomaly

TEST(Messages, ThresholdAnomalyMatchesTheContractExampleExactly) {
    const Json produced = parse(machinaedge::serialize_anomaly("gateway-01", threshold_event()));
    EXPECT_EQ(produced,
              read_json(repo_path("contracts/examples/valid/anomaly-event.threshold-high.json")));
}

TEST(Messages, CommunicationLossHasNoMetricFields) {
    AnomalyEvent event;
    event.event_id = "0b9d4e0a-1c2d-4e3f-8a4b-5c6d7e8f9a02";
    event.machine_id = "machine-01";
    event.timestamp = std::chrono::system_clock::time_point{std::chrono::seconds{1796380260}};
    event.kind = AnomalyKind::kCommunicationLoss;
    event.severity = Severity::kHigh;
    event.message = "No successful Modbus read for 5 consecutive polls";
    const Json produced = parse(machinaedge::serialize_anomaly("gateway-01", event));
    EXPECT_EQ(produced.contains("metric"), false);
    EXPECT_EQ(produced.contains("value"), false);
    EXPECT_EQ(produced.contains("unit"), false);
    expect_same_shape(
        produced,
        read_json(repo_path("contracts/examples/valid/anomaly-event.communication-loss.json")));
}

TEST(Messages, DiagnosisIsSerialisedWhenPresent) {
    AnomalyEvent event = threshold_event();
    event.metric = Metric::kVibration;
    event.value = 9.5;
    event.threshold = 8.0;
    event.diagnosis = machinaedge::Diagnosis{
        "bearing_wear",
        "Motor bearing wear suspected",
        "Inspect motor bearings and lubrication; check shaft alignment",
        {"vibration high: 9.5 mm/s", "temperature high: 95.0 celsius", "motor_speed low: 900 rpm"}};
    const Json produced = parse(machinaedge::serialize_anomaly("gateway-01", event));
    expect_same_shape(produced, read_json(repo_path(
                                    "contracts/examples/valid/anomaly-event.with-diagnosis.json")));
    EXPECT_EQ(produced.at("diagnosis").at("evidence").size(), 3U);
}

TEST(Messages, AnomalyRejectsEventsThatMissFieldsRequiredByTheirKind) {
    AnomalyEvent no_threshold = threshold_event();
    no_threshold.threshold.reset();
    EXPECT_FALSE(machinaedge::serialize_anomaly("gateway-01", no_threshold).ok());

    AnomalyEvent no_metric = threshold_event();
    no_metric.metric.reset();
    EXPECT_FALSE(machinaedge::serialize_anomaly("gateway-01", no_metric).ok());

    AnomalyEvent outlier_without_value = threshold_event();
    outlier_without_value.kind = AnomalyKind::kStatisticalOutlier;
    outlier_without_value.value.reset();
    EXPECT_FALSE(machinaedge::serialize_anomaly("gateway-01", outlier_without_value).ok());

    AnomalyEvent outlier = threshold_event();
    outlier.kind = AnomalyKind::kStatisticalOutlier;
    outlier.threshold.reset();  // not needed for outliers
    outlier.z_score = 4.2;
    outlier.baseline_mean = 65.0;
    outlier.baseline_stddev = 0.4;
    EXPECT_TRUE(machinaedge::serialize_anomaly("gateway-01", outlier).ok());
}

TEST(Messages, AnomalyRejectsInvalidValues) {
    const auto rejects = [](const std::function<void(AnomalyEvent&)>& mutate) {
        AnomalyEvent event = threshold_event();
        mutate(event);
        return !machinaedge::serialize_anomaly("gateway-01", event).ok();
    };
    EXPECT_TRUE(rejects([](AnomalyEvent& e) { e.event_id = "nope"; }));
    EXPECT_TRUE(rejects([](AnomalyEvent& e) { e.machine_id = "Machine 01"; }));
    EXPECT_TRUE(rejects([](AnomalyEvent& e) { e.message.clear(); }));
    EXPECT_TRUE(rejects([](AnomalyEvent& e) { e.message = std::string(501, 'x'); }));
    EXPECT_FALSE(rejects([](AnomalyEvent& e) { e.message = std::string(500, 'x'); }));
    EXPECT_TRUE(rejects([](AnomalyEvent& e) { e.value = std::nan(""); }));
    EXPECT_TRUE(
        rejects([](AnomalyEvent& e) { e.threshold = std::numeric_limits<double>::infinity(); }));
    EXPECT_TRUE(rejects([](AnomalyEvent& e) { e.baseline_stddev = -1.0; }));
    EXPECT_TRUE(rejects([](AnomalyEvent& e) {
        e.diagnosis =
            machinaedge::Diagnosis{"bearing_wear", "cause", "inspect", {}};  // no evidence
    }));
    EXPECT_TRUE(rejects([](AnomalyEvent& e) {
        e.diagnosis = machinaedge::Diagnosis{
            "Bearing Wear", "cause", "inspect", {"evidence"}};  // bad rule id
    }));
    EXPECT_FALSE(machinaedge::serialize_anomaly("Bad Gateway", threshold_event()).ok());
}

TEST(Messages, ResolvedAtIsSerialisedAsUtc) {
    AnomalyEvent event = threshold_event();
    event.resolved_at =
        std::chrono::system_clock::time_point{std::chrono::milliseconds{1796380220500LL}};
    EXPECT_EQ(parse(machinaedge::serialize_anomaly("gateway-01", event)).at("resolved_at"),
              "2026-12-04T10:30:20.500Z");
}

// ---------------------------------------------------------------- files for the Python contract
// test

// The Python test (tests/integration/test_cpp_contract_output.py) validates these files against the
// real JSON Schemas. This proves that what the gateway really emits satisfies the contracts.
TEST(Messages, WritesSerialisedMessagesForSchemaValidation) {
#ifdef MACHINAEDGE_CONTRACT_OUTPUT_DIR
    const std::filesystem::path directory(MACHINAEDGE_CONTRACT_OUTPUT_DIR);
    std::filesystem::create_directories(directory);
    const auto write = [&](const std::string& name, const machinaedge::Serialised& result) {
        ASSERT_TRUE(result.ok()) << name;
        std::ofstream(directory / name) << result.value() << '\n';
    };
    const TelemetryEnvelope envelope{kMessageId, "gateway-01", 7};
    write("telemetry.normal.json", machinaedge::serialize_telemetry(envelope, normal_sample()));
    Sample full = normal_sample();
    full.readings[Metric::kCurrent] = {8.4, Quality::kGood};
    full.readings[Metric::kVoltage] = {230.0, Quality::kGood};
    full.readings[Metric::kTemperature] = {131.7, Quality::kSuspect};
    write("telemetry.full.json", machinaedge::serialize_telemetry(envelope, full));
    write("anomaly-event.threshold.json",
          machinaedge::serialize_anomaly("gateway-01", threshold_event()));

    AnomalyEvent with_diagnosis = threshold_event();
    with_diagnosis.diagnosis = machinaedge::Diagnosis{
        "bearing_wear", "Bearing wear suspected", "Inspect bearings", {"vibration high"}};
    with_diagnosis.resolved_at = with_diagnosis.timestamp + std::chrono::seconds(5);
    write("anomaly-event.diagnosis.json",
          machinaedge::serialize_anomaly("gateway-01", with_diagnosis));

    AnomalyEvent loss = threshold_event();
    loss.kind = AnomalyKind::kCommunicationLoss;
    loss.metric.reset();
    loss.value.reset();
    loss.threshold.reset();
    write("anomaly-event.loss.json", machinaedge::serialize_anomaly("gateway-01", loss));
#else
    GTEST_SKIP() << "MACHINAEDGE_CONTRACT_OUTPUT_DIR is not defined";
#endif
}

}  // namespace
