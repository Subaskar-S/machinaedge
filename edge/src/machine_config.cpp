#include "machinaedge/machine_config.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <set>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>

namespace machinaedge {
namespace {

using Json = nlohmann::json;

constexpr std::uintmax_t kMaxConfigFileBytes = std::uintmax_t{1024} * 1024;
constexpr std::int64_t kMaxRegisterAddress = 465536;
constexpr std::int64_t kAddressSpace = 65536;
constexpr std::int64_t kMaxPort = 65535;
constexpr std::int64_t kMaxUnitId = 247;
constexpr std::int64_t kMinMillis = 100;
constexpr std::int64_t kMaxMillis = 60000;
constexpr std::int64_t kMaxRetries = 100;
constexpr std::int64_t kMinWindowSize = 10;
constexpr std::int64_t kMaxWindowSize = 10000;
constexpr std::int64_t kMinRuleWindowSeconds = 1;
constexpr std::int64_t kMaxRuleWindowSeconds = 3600;
constexpr std::size_t kMaxHostLength = 253;
constexpr std::size_t kMaxNameLength = 100;
constexpr std::size_t kMaxCauseLength = 200;
constexpr std::size_t kMaxInspectionLength = 300;
constexpr std::size_t kMaxApproverLength = 200;
constexpr std::size_t kMinRuleConditions = 2;

constexpr std::string_view kSupportedSchemaVersion = "1.0";

class Issues {
  public:
    void add(const std::string& path, std::string message) {
        issues_.push_back({path, std::move(message)});
    }
    [[nodiscard]] std::size_t count() const noexcept {
        return issues_.size();
    }
    [[nodiscard]] std::vector<ConfigIssue> take() {
        return std::move(issues_);
    }

  private:
    std::vector<ConfigIssue> issues_;
};

std::string child(const std::string& base, std::string_view key) {
    return base.empty() ? std::string(key) : base + "." + std::string(key);
}

std::string element(const std::string& base, std::size_t index) {
    return base + "[" + std::to_string(index) + "]";
}

std::string in_quotes(std::string_view text) {
    return "\"" + std::string(text) + "\"";
}

// ---------------------------------------------------------------- text format checks

bool is_lower_alnum(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

bool is_hex_lower(char c) noexcept {
    return is_digit(c) || (c >= 'a' && c <= 'f');
}

/// ^[a-z0-9][a-z0-9-]{1,62}$
bool is_identifier(std::string_view text) {
    constexpr std::size_t kMin = 2;
    constexpr std::size_t kMax = 63;
    if (text.size() < kMin || text.size() > kMax || !is_lower_alnum(text.front())) {
        return false;
    }
    return std::ranges::all_of(text, [](char c) { return is_lower_alnum(c) || c == '-'; });
}

/// ^[a-z][a-z0-9_]{1,63}$
bool is_snake_id(std::string_view text) {
    constexpr std::size_t kMin = 2;
    constexpr std::size_t kMax = 64;
    if (text.size() < kMin || text.size() > kMax || text.front() < 'a' || text.front() > 'z') {
        return false;
    }
    return std::ranges::all_of(text, [](char c) { return is_lower_alnum(c) || c == '_'; });
}

bool is_uuid(std::string_view text) {
    constexpr std::size_t kLength = 36;
    constexpr std::array<std::size_t, 4> kDashes{8, 13, 18, 23};
    if (text.size() != kLength) {
        return false;
    }
    for (std::size_t i = 0; i < kLength; ++i) {
        const bool dash = std::ranges::find(kDashes, i) != kDashes.end();
        if (dash ? text.at(i) != '-' : !is_hex_lower(text.at(i))) {
            return false;
        }
    }
    return true;
}

/// Parse exactly `count` digits from `text` at `start`; nullopt if any is not a digit.
std::optional<int> digits(std::string_view text, std::size_t start, std::size_t count) {
    constexpr int kBase = 10;
    if (start + count > text.size()) {
        return std::nullopt;
    }
    int value = 0;
    for (const char c : text.substr(start, count)) {
        if (!is_digit(c)) {
            return std::nullopt;
        }
        value = (value * kBase) + (c - '0');
    }
    return value;
}

/// YYYY-MM-DDTHH:MM:SS[.f{1,6}]Z (UTC only, offsets are rejected).
bool is_utc_timestamp(std::string_view text) {
    constexpr std::size_t kBaseLength = 19;  // YYYY-MM-DDTHH:MM:SS
    constexpr std::size_t kMaxFractionDigits = 6;
    constexpr int kMaxMonth = 12;
    constexpr int kMaxDay = 31;
    constexpr int kMaxHour = 23;
    constexpr int kMaxMinuteOrSecond = 59;
    if (text.size() <= kBaseLength || text.back() != 'Z') {
        return false;
    }
    const auto year = digits(text, 0, 4);
    const auto month = digits(text, 5, 2);
    const auto day = digits(text, 8, 2);
    const auto hour = digits(text, 11, 2);
    const auto minute = digits(text, 14, 2);
    const auto second = digits(text, 17, 2);
    const bool separators = text.at(4) == '-' && text.at(7) == '-' && text.at(10) == 'T' &&
                            text.at(13) == ':' && text.at(16) == ':';
    if (!separators || !year || !month || !day || !hour || !minute || !second) {
        return false;
    }
    const std::string_view fraction = text.substr(kBaseLength, text.size() - kBaseLength - 1);
    if (!fraction.empty() &&
        (fraction.front() != '.' || fraction.size() < 2 ||
         fraction.size() - 1 > kMaxFractionDigits || !digits(fraction, 1, fraction.size() - 1))) {
        return false;
    }
    return *month >= 1 && *month <= kMaxMonth && *day >= 1 && *day <= kMaxDay &&
           *hour <= kMaxHour && *minute <= kMaxMinuteOrSecond && *second <= kMaxMinuteOrSecond;
}

// ---------------------------------------------------------------- JSON field readers

bool expect_object(const Json& value, const std::string& path, Issues& issues) {
    if (!value.is_object()) {
        issues.add(path, "must be an object");
        return false;
    }
    return true;
}

void reject_unknown_keys(const Json& object, std::span<const std::string_view> allowed,
                         const std::string& path, Issues& issues) {
    for (auto it = object.begin(); it != object.end(); ++it) {
        const std::string& key = it.key();
        if (std::ranges::find(allowed, std::string_view(key)) == allowed.end()) {
            issues.add(child(path, key), "unknown field (additional properties are not allowed)");
        }
    }
}

const Json* find_field(const Json& object, std::string_view key, const std::string& path,
                       bool required, Issues& issues) {
    const auto it = object.find(std::string(key));
    if (it == object.end()) {
        if (required) {
            issues.add(child(path, key), "is required");
        }
        return nullptr;
    }
    return &*it;
}

struct StringLimits {
    std::size_t min_length{1};
    std::size_t max_length{kMaxNameLength};
};

std::optional<std::string> read_string(const Json& object, std::string_view key,
                                       const std::string& path, bool required, StringLimits limits,
                                       Issues& issues) {
    const Json* field = find_field(object, key, path, required, issues);
    if (field == nullptr) {
        return std::nullopt;
    }
    const std::string where = child(path, key);
    if (!field->is_string()) {
        issues.add(where, "must be a string");
        return std::nullopt;
    }
    auto text = field->get<std::string>();
    if (text.size() < limits.min_length || text.size() > limits.max_length) {
        issues.add(where, "length must be between " + std::to_string(limits.min_length) + " and " +
                              std::to_string(limits.max_length));
        return std::nullopt;
    }
    return text;
}

struct IntegerLimits {
    std::int64_t min_value;
    std::int64_t max_value;
};

std::optional<std::int64_t> read_integer(const Json& object, std::string_view key,
                                         const std::string& path, bool required,
                                         IntegerLimits limits, Issues& issues) {
    const Json* field = find_field(object, key, path, required, issues);
    if (field == nullptr) {
        return std::nullopt;
    }
    const std::string where = child(path, key);
    if (!field->is_number_integer()) {
        issues.add(where, "must be an integer");
        return std::nullopt;
    }
    constexpr auto kInt64Max = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (field->is_number_unsigned() && field->get<std::uint64_t>() > kInt64Max) {
        issues.add(where, "is too large");
        return std::nullopt;
    }
    const auto number = field->get<std::int64_t>();
    if (number < limits.min_value || number > limits.max_value) {
        issues.add(where, "must be between " + std::to_string(limits.min_value) + " and " +
                              std::to_string(limits.max_value) + ", got " + std::to_string(number));
        return std::nullopt;
    }
    return number;
}

std::optional<double> read_number(const Json& object, std::string_view key, const std::string& path,
                                  bool required, Issues& issues) {
    const Json* field = find_field(object, key, path, required, issues);
    if (field == nullptr) {
        return std::nullopt;
    }
    const std::string where = child(path, key);
    if (!field->is_number()) {
        issues.add(where, "must be a number");
        return std::nullopt;
    }
    const auto number = field->get<double>();
    if (!std::isfinite(number)) {
        issues.add(where, "must be finite");
        return std::nullopt;
    }
    return number;
}

// ---------------------------------------------------------------- connection

void parse_connection(const Json& root, MachineConfig& out, Issues& issues) {
    const std::string path = "connection";
    const Json* section = find_field(root, "connection", "", true, issues);
    if (section == nullptr || !expect_object(*section, path, issues)) {
        return;
    }
    static constexpr std::array<std::string_view, 7> kAllowed{"host",
                                                              "port",
                                                              "unit_id",
                                                              "timeout_ms",
                                                              "poll_interval_ms",
                                                              "max_retries",
                                                              "retry_backoff_ms"};
    reject_unknown_keys(*section, kAllowed, path, issues);

    ConnectionSettings& connection = out.connection;
    if (auto host = read_string(*section, "host", path, true, {1, kMaxHostLength}, issues)) {
        connection.host = std::move(*host);
    }
    if (const auto port = read_integer(*section, "port", path, true, {1, kMaxPort}, issues)) {
        connection.port = static_cast<std::uint16_t>(*port);
    }
    if (const auto unit = read_integer(*section, "unit_id", path, true, {0, kMaxUnitId}, issues)) {
        connection.unit_id = static_cast<std::uint8_t>(*unit);
    }
    if (const auto timeout =
            read_integer(*section, "timeout_ms", path, true, {kMinMillis, kMaxMillis}, issues)) {
        connection.timeout = std::chrono::milliseconds(*timeout);
    }
    if (const auto poll = read_integer(*section, "poll_interval_ms", path, true,
                                       {kMinMillis, kMaxMillis}, issues)) {
        connection.poll_interval = std::chrono::milliseconds(*poll);
    }
    if (const auto retries =
            read_integer(*section, "max_retries", path, false, {0, kMaxRetries}, issues)) {
        connection.max_retries = static_cast<int>(*retries);
    }
    if (const auto backoff = read_integer(*section, "retry_backoff_ms", path, false,
                                          {kMinMillis, kMaxMillis}, issues)) {
        connection.retry_backoff = std::chrono::milliseconds(*backoff);
    }
}

// ---------------------------------------------------------------- registers

std::optional<Order> read_order(const Json& object, std::string_view key, const std::string& path,
                                Issues& issues) {
    const Json* field = find_field(object, key, path, false, issues);
    if (field == nullptr) {
        return Order::kBig;
    }
    if (field->is_string()) {
        if (const auto order = parse_order(field->get<std::string>())) {
            return order;
        }
    }
    issues.add(child(path, key), R"(must be "big" or "little")");
    return std::nullopt;
}

/// name, unit and function code.
void read_register_identity(const Json& entry, const std::string& path,
                            AddressConvention convention, RegisterMapping& mapping,
                            Issues& issues) {
    const auto name = read_string(entry, "name", path, true, {}, issues);
    const auto metric = name ? parse_metric(*name) : std::nullopt;
    if (name && !metric) {
        issues.add(child(path, "name"), "unknown metric " + in_quotes(*name));
    }
    if (metric) {
        mapping.metric = *metric;
    }
    const auto unit = read_string(entry, "unit", path, true, {}, issues);
    if (unit && metric && *unit != canonical_unit(*metric)) {
        issues.add(child(path, "unit"), "must be " + in_quotes(canonical_unit(*metric)) + " for " +
                                            std::string(metric_name(*metric)) + ", got " +
                                            in_quotes(*unit));
    }
    const auto function_code = read_integer(entry, "function_code", path, true, {3, 4}, issues);
    if (function_code) {
        mapping.function_code = static_cast<std::uint8_t>(*function_code);
        if (*function_code == 4 && convention == AddressConvention::kModicon4xxxx) {
            issues.add(child(path, "function_code"),
                       "modicon_4xxxx addresses are holding registers; use function code 3, or "
                       "address_convention \"pdu\" for input registers");
        }
    }
}

/// data type, byte and word order, scale, offset, valid range.
void read_register_layout(const Json& entry, const std::string& path, RegisterMapping& mapping,
                          Issues& issues) {
    if (const auto type_name = read_string(entry, "data_type", path, true, {}, issues)) {
        if (const auto type = parse_data_type(*type_name)) {
            mapping.layout.data_type = *type;
        } else {
            issues.add(child(path, "data_type"), "unknown data type " + in_quotes(*type_name));
        }
    }
    if (const auto order = read_order(entry, "byte_order", path, issues)) {
        mapping.layout.byte_order = *order;
    }
    if (const auto order = read_order(entry, "word_order", path, issues)) {
        mapping.layout.word_order = *order;
    }
    if (const auto scale = read_number(entry, "scale", path, true, issues)) {
        if (*scale == 0.0) {
            issues.add(child(path, "scale"), "must not be 0");
        }
        mapping.layout.scale = *scale;
    }
    if (const auto offset = read_number(entry, "offset", path, false, issues)) {
        mapping.layout.offset = *offset;
    }
    mapping.valid_min = read_number(entry, "valid_min", path, false, issues);
    mapping.valid_max = read_number(entry, "valid_max", path, false, issues);
    if (mapping.valid_min && mapping.valid_max && *mapping.valid_min > *mapping.valid_max) {
        issues.add(child(path, "valid_min"), "must not be greater than valid_max");
    }
}

std::string address_range_text(AddressConvention convention) {
    return convention == AddressConvention::kPdu
               ? R"("pdu" (0-65535))"
               : R"("modicon_4xxxx" (40001-49999 or 400001-465536))";
}

void read_register_address(const Json& entry, const std::string& path, AddressConvention convention,
                           RegisterMapping& mapping, Issues& issues) {
    const auto address =
        read_integer(entry, "address", path, true, {0, kMaxRegisterAddress}, issues);
    if (!address) {
        return;
    }
    const auto pdu = to_pdu_address(convention, *address);
    if (!pdu) {
        issues.add(child(path, "address"), std::to_string(*address) +
                                               " is not valid for address_convention " +
                                               address_range_text(convention));
        return;
    }
    mapping.pdu_address = *pdu;
    const auto width = static_cast<std::int64_t>(register_count(mapping.layout.data_type));
    if (static_cast<std::int64_t>(*pdu) + width > kAddressSpace) {
        issues.add(child(path, "address"), "the value would extend past register 65535");
    }
}

void parse_register(const Json& entry, const std::string& path, AddressConvention convention,
                    MachineConfig& out, Issues& issues) {
    if (!expect_object(entry, path, issues)) {
        return;
    }
    static constexpr std::array<std::string_view, 11> kAllowed{
        "name",  "address", "function_code", "data_type", "byte_order", "word_order",
        "scale", "offset",  "unit",          "valid_min", "valid_max"};
    reject_unknown_keys(entry, kAllowed, path, issues);

    const std::size_t issues_before = issues.count();
    RegisterMapping mapping;
    read_register_identity(entry, path, convention, mapping, issues);
    read_register_layout(entry, path, mapping, issues);
    read_register_address(entry, path, convention, mapping, issues);
    if (issues.count() == issues_before) {
        out.registers.push_back(mapping);
    }
}

bool ranges_overlap(const RegisterMapping& a, const RegisterMapping& b) {
    const std::size_t a_end = a.pdu_address + register_count(a.layout.data_type);
    const std::size_t b_end = b.pdu_address + register_count(b.layout.data_type);
    return a.pdu_address < b_end && b.pdu_address < a_end;
}

void check_register_set(const MachineConfig& config, Issues& issues) {
    std::set<Metric> mapped;
    const auto& registers = config.registers;
    for (std::size_t i = 0; i < registers.size(); ++i) {
        if (!mapped.insert(registers.at(i).metric).second) {
            issues.add(element("registers", i) + ".name",
                       "metric " + std::string(metric_name(registers.at(i).metric)) +
                           " is mapped more than once");
        }
        for (std::size_t j = i + 1; j < registers.size(); ++j) {
            if (registers.at(i).function_code == registers.at(j).function_code &&
                ranges_overlap(registers.at(i), registers.at(j))) {
                issues.add(element("registers", j) + ".address",
                           "overlaps registers[" + std::to_string(i) + "] (" +
                               std::string(metric_name(registers.at(i).metric)) + ")");
            }
        }
    }
    for (const Metric required : kRequiredMetrics) {
        if (!mapped.contains(required)) {
            issues.add("registers",
                       "must map the required metric " + in_quotes(metric_name(required)));
        }
    }
}

void parse_registers(const Json& root, AddressConvention convention, MachineConfig& out,
                     Issues& issues) {
    const Json* section = find_field(root, "registers", "", true, issues);
    if (section == nullptr) {
        return;
    }
    if (!section->is_array() || section->empty()) {
        issues.add("registers", "must be a non-empty array");
        return;
    }
    std::size_t index = 0;
    for (const Json& entry : *section) {
        parse_register(entry, element("registers", index++), convention, out, issues);
    }
    if (out.registers.size() == section->size()) {
        check_register_set(out, issues);
    }
}

std::set<Metric> mapped_metrics(const MachineConfig& config) {
    std::set<Metric> mapped;
    for (const RegisterMapping& mapping : config.registers) {
        mapped.insert(mapping.metric);
    }
    return mapped;
}

// ---------------------------------------------------------------- thresholds, anomaly

void check_threshold_order(const Thresholds& limits, const std::string& path, Issues& issues) {
    if (limits.critical_low && limits.warning_low && *limits.critical_low > *limits.warning_low) {
        issues.add(path, "critical_low must not be above warning_low");
    }
    if (limits.warning_high && limits.critical_high &&
        *limits.warning_high > *limits.critical_high) {
        issues.add(path, "warning_high must not be above critical_high");
    }
    const auto lowest_high = limits.warning_high ? limits.warning_high : limits.critical_high;
    const auto highest_low = limits.warning_low ? limits.warning_low : limits.critical_low;
    if (lowest_high && highest_low && *highest_low >= *lowest_high) {
        issues.add(path, "low limits must be below high limits");
    }
}

void parse_metric_thresholds(const Json& value, const std::string& path, Thresholds& limits,
                             Issues& issues) {
    static constexpr std::array<std::string_view, 4> kAllowed{"warning_low", "warning_high",
                                                              "critical_low", "critical_high"};
    if (!expect_object(value, path, issues)) {
        return;
    }
    if (value.empty()) {
        issues.add(path, "must define at least one limit");
    }
    reject_unknown_keys(value, kAllowed, path, issues);
    limits.warning_low = read_number(value, "warning_low", path, false, issues);
    limits.warning_high = read_number(value, "warning_high", path, false, issues);
    limits.critical_low = read_number(value, "critical_low", path, false, issues);
    limits.critical_high = read_number(value, "critical_high", path, false, issues);
    check_threshold_order(limits, path, issues);
}

void parse_thresholds(const Json& root, MachineConfig& out, Issues& issues) {
    const Json* section = find_field(root, "thresholds", "", false, issues);
    if (section == nullptr || !expect_object(*section, "thresholds", issues)) {
        return;
    }
    const std::set<Metric> mapped = mapped_metrics(out);
    for (auto it = section->begin(); it != section->end(); ++it) {
        const std::string path = child("thresholds", it.key());
        const auto metric = parse_metric(it.key());
        if (!metric) {
            issues.add(path, "unknown metric");
            continue;
        }
        if (!mapped.contains(*metric)) {
            issues.add(path, "metric is not mapped in registers");
        }
        Thresholds limits;
        parse_metric_thresholds(it.value(), path, limits, issues);
        out.thresholds[*metric] = limits;
    }
}

void parse_anomaly(const Json& root, MachineConfig& out, Issues& issues) {
    const Json* section = find_field(root, "anomaly", "", false, issues);
    if (section == nullptr || !expect_object(*section, "anomaly", issues)) {
        return;
    }
    static constexpr std::array<std::string_view, 2> kAllowed{"window_size", "z_score_threshold"};
    reject_unknown_keys(*section, kAllowed, "anomaly", issues);
    if (const auto window = read_integer(*section, "window_size", "anomaly", false,
                                         {kMinWindowSize, kMaxWindowSize}, issues)) {
        out.anomaly.window_size = static_cast<std::size_t>(*window);
    }
    if (const auto z = read_number(*section, "z_score_threshold", "anomaly", false, issues)) {
        if (*z <= 0.0) {
            issues.add("anomaly.z_score_threshold", "must be greater than 0");
        } else {
            out.anomaly.z_score_threshold = *z;
        }
    }
}

// ---------------------------------------------------------------- diagnosis rules

void parse_condition(const Json& condition, const std::string& path, const std::set<Metric>& mapped,
                     std::set<Metric>& seen, DiagnosisRule& rule, Issues& issues) {
    static constexpr std::array<std::string_view, 2> kAllowed{"metric", "direction"};
    if (!expect_object(condition, path, issues)) {
        return;
    }
    reject_unknown_keys(condition, kAllowed, path, issues);
    const auto metric_text = read_string(condition, "metric", path, true, {}, issues);
    const auto direction_text = read_string(condition, "direction", path, true, {}, issues);
    const auto metric = metric_text ? parse_metric(*metric_text) : std::nullopt;
    if (metric_text && !metric) {
        issues.add(child(path, "metric"), "unknown metric " + in_quotes(*metric_text));
    }
    if (direction_text && *direction_text != "high" && *direction_text != "low") {
        issues.add(child(path, "direction"), R"(must be "high" or "low")");
    }
    if (metric && !mapped.contains(*metric)) {
        issues.add(child(path, "metric"), "metric is not mapped in registers");
    }
    if (metric && !seen.insert(*metric).second) {
        issues.add(child(path, "metric"), "appears more than once in this rule");
    }
    if (metric && direction_text) {
        rule.conditions.push_back(
            {*metric, *direction_text == "high" ? Direction::kHigh : Direction::kLow});
    }
}

void parse_conditions(const Json& entry, const std::string& path, const std::set<Metric>& mapped,
                      DiagnosisRule& rule, Issues& issues) {
    const Json* conditions = find_field(entry, "conditions", path, true, issues);
    if (conditions == nullptr) {
        return;
    }
    const std::string conditions_path = child(path, "conditions");
    if (!conditions->is_array() || conditions->size() < kMinRuleConditions) {
        issues.add(conditions_path, "must be an array with at least 2 conditions");
        return;
    }
    std::set<Metric> seen;
    std::size_t index = 0;
    for (const Json& condition : *conditions) {
        parse_condition(condition, element(conditions_path, index++), mapped, seen, rule, issues);
    }
}

void parse_rule(const Json& entry, const std::string& path, const std::set<Metric>& mapped,
                MachineConfig& out, Issues& issues) {
    static constexpr std::array<std::string_view, 5> kAllowed{
        "id", "likely_cause", "recommended_inspection", "window_seconds", "conditions"};
    if (!expect_object(entry, path, issues)) {
        return;
    }
    reject_unknown_keys(entry, kAllowed, path, issues);
    const std::size_t issues_before = issues.count();
    DiagnosisRule rule;

    if (auto id = read_string(entry, "id", path, true, {}, issues)) {
        if (!is_snake_id(*id)) {
            issues.add(child(path, "id"), "must match ^[a-z][a-z0-9_]{1,63}$");
        }
        rule.id = std::move(*id);
    }
    if (auto cause = read_string(entry, "likely_cause", path, true, {1, kMaxCauseLength}, issues)) {
        rule.likely_cause = std::move(*cause);
    }
    if (auto inspection = read_string(entry, "recommended_inspection", path, true,
                                      {1, kMaxInspectionLength}, issues)) {
        rule.recommended_inspection = std::move(*inspection);
    }
    if (const auto window = read_integer(entry, "window_seconds", path, false,
                                         {kMinRuleWindowSeconds, kMaxRuleWindowSeconds}, issues)) {
        rule.window = std::chrono::seconds(*window);
    }
    parse_conditions(entry, path, mapped, rule, issues);
    if (issues.count() == issues_before) {
        out.diagnosis_rules.push_back(std::move(rule));
    }
}

void parse_diagnosis_rules(const Json& root, MachineConfig& out, Issues& issues) {
    const Json* section = find_field(root, "diagnosis_rules", "", false, issues);
    if (section == nullptr) {
        return;
    }
    if (!section->is_array()) {
        issues.add("diagnosis_rules", "must be an array");
        return;
    }
    const std::set<Metric> mapped = mapped_metrics(out);
    std::size_t index = 0;
    for (const Json& entry : *section) {
        parse_rule(entry, element("diagnosis_rules", index++), mapped, out, issues);
    }
    std::set<std::string> ids;
    for (const DiagnosisRule& rule : out.diagnosis_rules) {
        if (!ids.insert(rule.id).second) {
            issues.add("diagnosis_rules", "duplicate rule id " + in_quotes(rule.id));
        }
    }
}

// ---------------------------------------------------------------- provenance

void require_approval_fields(const std::string& path, bool proposal, bool approver,
                             bool approved_at, Issues& issues) {
    const std::string reason = "is required: AI-proposed mappings need recorded human approval";
    if (!proposal) {
        issues.add(child(path, "proposal_id"), reason);
    }
    if (!approver) {
        issues.add(child(path, "approved_by"), reason);
    }
    if (!approved_at) {
        issues.add(child(path, "approved_at"), reason);
    }
}

void parse_provenance(const Json& root, MachineConfig& out, Issues& issues) {
    const std::string path = "provenance";
    const Json* section = find_field(root, "provenance", "", true, issues);
    if (section == nullptr || !expect_object(*section, path, issues)) {
        return;
    }
    static constexpr std::array<std::string_view, 4> kAllowed{"origin", "proposal_id",
                                                              "approved_by", "approved_at"};
    reject_unknown_keys(*section, kAllowed, path, issues);

    const auto origin = read_string(*section, "origin", path, true, {}, issues);
    if (origin && *origin != "manual" && *origin != "ai_mapping") {
        issues.add(child(path, "origin"), R"(must be "manual" or "ai_mapping")");
    }
    const auto proposal = read_string(*section, "proposal_id", path, false, {}, issues);
    const auto approver =
        read_string(*section, "approved_by", path, false, {1, kMaxApproverLength}, issues);
    const auto approved_at = read_string(*section, "approved_at", path, false, {}, issues);
    if (proposal && !is_uuid(*proposal)) {
        issues.add(child(path, "proposal_id"), "must be a lowercase UUID");
    }
    if (approved_at && !is_utc_timestamp(*approved_at)) {
        issues.add(child(path, "approved_at"), "must be a UTC ISO 8601 timestamp ending in Z");
    }
    // An AI-proposed mapping is only usable after a named person approved it (requirement 3.4).
    if (origin && *origin == "ai_mapping") {
        out.provenance.origin = ProvenanceOrigin::kAiMapping;
        require_approval_fields(path, proposal.has_value(), approver.has_value(),
                                approved_at.has_value(), issues);
    }
    out.provenance.proposal_id = proposal.value_or("");
    out.provenance.approved_by = approver.value_or("");
    out.provenance.approved_at = approved_at.value_or("");
}

ParseResult failure(std::vector<ConfigIssue> issues) {
    ParseResult result;
    result.issues = std::move(issues);
    return result;
}

ParseResult failure(const std::string& path, std::string message) {
    return failure({ConfigIssue{path, std::move(message)}});
}

void parse_header(const Json& document, MachineConfig& config, Issues& issues) {
    const auto version = read_string(document, "schema_version", "", true, {}, issues);
    if (version && *version != kSupportedSchemaVersion) {
        issues.add("schema_version",
                   "unsupported version " + in_quotes(*version) + " (supported: 1.0)");
    }
    if (auto id = read_string(document, "machine_id", "", true, {}, issues)) {
        if (!is_identifier(*id)) {
            issues.add("machine_id", "must match ^[a-z0-9][a-z0-9-]{1,62}$");
        }
        config.machine_id = std::move(*id);
    }
    if (auto name = read_string(document, "name", "", true, {}, issues)) {
        config.name = std::move(*name);
    }
}

}  // namespace

ParseResult parse_machine_config(const Json& document,
                                 const std::optional<std::string>& host_override) {
    static constexpr std::array<std::string_view, 10> kAllowed{
        "schema_version", "machine_id", "name",    "connection",      "address_convention",
        "registers",      "thresholds", "anomaly", "diagnosis_rules", "provenance"};
    Issues issues;
    MachineConfig config;
    if (!expect_object(document, "", issues)) {
        return failure(issues.take());
    }
    reject_unknown_keys(document, kAllowed, "", issues);
    parse_header(document, config, issues);
    parse_connection(document, config, issues);

    std::optional<AddressConvention> convention;
    if (const auto text = read_string(document, "address_convention", "", true, {}, issues)) {
        convention = parse_address_convention(*text);
        if (!convention) {
            issues.add("address_convention",
                       R"(must be "pdu" or "modicon_4xxxx", got )" + in_quotes(*text));
        }
    }
    if (convention) {
        parse_registers(document, *convention, config, issues);
    }
    parse_thresholds(document, config, issues);
    parse_anomaly(document, config, issues);
    parse_diagnosis_rules(document, config, issues);
    parse_provenance(document, config, issues);

    if (host_override && !host_override->empty()) {
        config.connection.host = *host_override;
    }
    if (issues.count() != 0) {
        return failure(issues.take());
    }
    ParseResult result;
    result.config = std::move(config);
    return result;
}

ParseResult load_machine_config_file(const std::filesystem::path& path,
                                     const std::optional<std::string>& host_override) {
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error) {
        return failure("file", "cannot read " + path.string() + ": " + error.message());
    }
    if (size > kMaxConfigFileBytes) {
        return failure("file", "larger than 1 MiB");
    }
    std::ifstream stream(path);
    if (!stream) {
        return failure("file", "cannot open " + path.string());
    }
    const Json document = Json::parse(stream, nullptr, false);
    if (document.is_discarded()) {
        return failure("file", "is not valid JSON");
    }
    return parse_machine_config(document, host_override);
}

std::vector<MachineConfig> LoadedDirectory::valid_configs() const {
    std::vector<MachineConfig> configs;
    for (const LoadedMachineFile& file : files) {
        if (file.result.config.has_value() && file.result.issues.empty()) {
            configs.push_back(*file.result.config);
        }
    }
    return configs;
}

namespace {

std::string endpoint_of(const MachineConfig& config) {
    return config.connection.host + ":" + std::to_string(config.connection.port) + "/" +
           std::to_string(config.connection.unit_id);
}

}  // namespace

LoadedDirectory load_machine_config_directory(const std::filesystem::path& directory,
                                              const std::optional<std::string>& host_override) {
    LoadedDirectory loaded;
    std::error_code error;
    if (!std::filesystem::is_directory(directory, error)) {
        loaded.directory_issues.push_back({"directory", "not a directory: " + directory.string()});
        return loaded;
    }
    std::vector<std::filesystem::path> paths;
    for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end;
         it.increment(error)) {
        if (it->is_regular_file() && it->path().extension() == ".json") {
            paths.push_back(it->path());
        }
    }
    if (error) {
        loaded.directory_issues.push_back(
            {"directory", "cannot list " + directory.string() + ": " + error.message()});
        return loaded;
    }
    std::ranges::sort(paths);

    std::set<std::string> machine_ids;
    std::set<std::string> endpoints;
    for (const auto& path : paths) {
        ParseResult result = load_machine_config_file(path, host_override);
        if (result.config.has_value() && result.issues.empty()) {
            const MachineConfig& config = *result.config;
            if (!machine_ids.insert(config.machine_id).second) {
                result.issues.push_back(
                    {"machine_id", "duplicate machine id " + in_quotes(config.machine_id)});
            }
            if (const std::string endpoint = endpoint_of(config);
                !endpoints.insert(endpoint).second) {
                result.issues.push_back({"connection", "another machine already uses " + endpoint});
            }
            if (!result.issues.empty()) {
                result.config.reset();
            }
        }
        loaded.files.push_back({path, std::move(result)});
    }
    return loaded;
}

}  // namespace machinaedge
