#include "machinaedge/messages.hpp"

#include "machinaedge/text_checks.hpp"
#include "machinaedge/time_format.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <cmath>
#include <optional>
#include <utility>

namespace machinaedge {
namespace {

using Json = nlohmann::json;

constexpr std::string_view kSchemaVersion = "1.0";
constexpr std::size_t kMaxMessageLength = 500;
constexpr std::size_t kMaxCauseLength = 200;
constexpr std::size_t kMaxInspectionLength = 300;

struct Identity {
    std::string_view gateway_id;
    std::string_view machine_id;
};

std::optional<std::string> check_ids(Identity identity) {
    if (!is_identifier(identity.gateway_id)) {
        return "gateway_id is not a valid identifier";
    }
    if (!is_identifier(identity.machine_id)) {
        return "machine_id is not a valid identifier";
    }
    return std::nullopt;
}

const char* quality_text(Quality quality) noexcept {
    return quality == Quality::kGood ? "good" : "suspect";
}

}  // namespace

Serialised serialize_telemetry(const TelemetryEnvelope& envelope, const Sample& sample) {
    if (!is_uuid(envelope.message_id)) {
        return SerialisationError{std::string("message_id is not a lowercase UUID")};
    }
    if (auto problem = check_ids({envelope.gateway_id, sample.machine_id})) {
        return SerialisationError{*problem};
    }
    for (const Metric required : kRequiredMetrics) {
        if (!sample.readings.contains(required)) {
            return SerialisationError{"sample is missing required metric " +
                                      std::string(metric_name(required))};
        }
    }
    Json metrics = Json::object();
    for (const auto& [metric, reading] : sample.readings) {
        if (!std::isfinite(reading.value)) {
            return SerialisationError{"metric " + std::string(metric_name(metric)) +
                                      " is not a finite number"};
        }
        metrics.emplace(std::string(metric_name(metric)),
                        Json{{"value", reading.value},
                             {"unit", canonical_unit(metric)},
                             {"quality", quality_text(reading.quality)}});
    }
    const Json document{{"schema_version", kSchemaVersion},
                        {"message_id", envelope.message_id},
                        {"gateway_id", envelope.gateway_id},
                        {"machine_id", sample.machine_id},
                        {"sequence", envelope.sequence},
                        {"timestamp", format_utc_timestamp(sample.timestamp)},
                        {"metrics", metrics}};
    return document.dump();
}

namespace {

using NumericField = std::pair<const char*, const std::optional<double>*>;

constexpr std::size_t kNumericFieldCount = 5;

std::array<NumericField, kNumericFieldCount> numeric_fields(const AnomalyEvent& event) {
    return {{{"value", &event.value},
             {"threshold", &event.threshold},
             {"baseline_mean", &event.baseline_mean},
             {"baseline_stddev", &event.baseline_stddev},
             {"z_score", &event.z_score}}};
}

bool requires_reading(AnomalyKind kind) noexcept {
    return kind == AnomalyKind::kThresholdHigh || kind == AnomalyKind::kThresholdLow ||
           kind == AnomalyKind::kStatisticalOutlier;
}

bool requires_threshold(AnomalyKind kind) noexcept {
    return kind == AnomalyKind::kThresholdHigh || kind == AnomalyKind::kThresholdLow;
}

std::optional<std::string> check_numbers(const AnomalyEvent& event) {
    for (const auto& [name, number] : numeric_fields(event)) {
        if (number->has_value() && !std::isfinite(**number)) {
            return std::string(name) + " is not a finite number";
        }
    }
    if (event.baseline_stddev && *event.baseline_stddev < 0.0) {
        return "baseline_stddev must not be negative";
    }
    return std::nullopt;
}

std::optional<std::string> check_required_fields(const AnomalyEvent& event) {
    if (requires_reading(event.kind) && (!event.metric || !event.value)) {
        return std::string(to_string(event.kind)) + " events need a metric and a value";
    }
    if (requires_threshold(event.kind) && !event.threshold) {
        return std::string(to_string(event.kind)) + " events need the threshold that was crossed";
    }
    if (event.message.empty() || event.message.size() > kMaxMessageLength) {
        return "message must be 1 to 500 characters";
    }
    return std::nullopt;
}

std::optional<std::string> check_diagnosis(const Diagnosis& diagnosis) {
    if (!is_snake_id(diagnosis.rule_id)) {
        return "diagnosis.rule_id is not a valid rule id";
    }
    if (diagnosis.likely_cause.empty() || diagnosis.likely_cause.size() > kMaxCauseLength) {
        return "diagnosis.likely_cause must be 1 to 200 characters";
    }
    if (diagnosis.recommended_inspection.empty() ||
        diagnosis.recommended_inspection.size() > kMaxInspectionLength) {
        return "diagnosis.recommended_inspection must be 1 to 300 characters";
    }
    if (diagnosis.evidence.empty()) {
        return "diagnosis needs at least one piece of evidence";
    }
    for (const std::string& line : diagnosis.evidence) {
        if (line.empty()) {
            return "diagnosis evidence lines must not be empty";
        }
    }
    return std::nullopt;
}

}  // namespace

Serialised serialize_anomaly(std::string_view gateway_id, const AnomalyEvent& event) {
    if (!is_uuid(event.event_id)) {
        return SerialisationError{std::string("event_id is not a lowercase UUID")};
    }
    if (auto problem = check_ids({gateway_id, event.machine_id})) {
        return SerialisationError{*problem};
    }
    if (auto problem = check_required_fields(event)) {
        return SerialisationError{*problem};
    }
    if (auto problem = check_numbers(event)) {
        return SerialisationError{*problem};
    }
    if (event.diagnosis) {
        if (auto problem = check_diagnosis(*event.diagnosis)) {
            return SerialisationError{*problem};
        }
    }

    Json document{{"schema_version", kSchemaVersion},
                  {"event_id", event.event_id},
                  {"gateway_id", std::string(gateway_id)},
                  {"machine_id", event.machine_id},
                  {"timestamp", format_utc_timestamp(event.timestamp)},
                  {"kind", to_string(event.kind)},
                  {"severity", to_string(event.severity)},
                  {"message", event.message}};
    if (event.metric) {
        document.emplace("metric", metric_name(*event.metric));
        document.emplace("unit", canonical_unit(*event.metric));
    }
    for (const auto& [name, number] : numeric_fields(event)) {
        if (number->has_value()) {
            document.emplace(name, **number);
        }
    }
    if (event.diagnosis) {
        document.emplace("diagnosis",
                         Json{{"rule_id", event.diagnosis->rule_id},
                              {"likely_cause", event.diagnosis->likely_cause},
                              {"recommended_inspection", event.diagnosis->recommended_inspection},
                              {"evidence", event.diagnosis->evidence}});
    }
    if (event.resolved_at) {
        document.emplace("resolved_at", format_utc_timestamp(*event.resolved_at));
    }
    return document.dump();
}

}  // namespace machinaedge
