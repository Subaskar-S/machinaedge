#pragma once

#include "machinaedge/address.hpp"
#include "machinaedge/metric.hpp"
#include "machinaedge/register_codec.hpp"

#include <nlohmann/json_fwd.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace machinaedge {

// Defaults for optional config fields (also documented in machine-config.v1.schema.json).
inline constexpr int kDefaultMaxRetries = 3;
inline constexpr std::chrono::milliseconds kDefaultRetryBackoff{500};
inline constexpr std::size_t kDefaultAnomalyWindow = 60;
inline constexpr double kDefaultZScoreThreshold = 3.0;
inline constexpr std::chrono::seconds kDefaultRuleWindow{30};

struct ConnectionSettings {
    std::string host;
    std::uint16_t port{0};
    std::uint8_t unit_id{0};
    std::chrono::milliseconds timeout{0};
    std::chrono::milliseconds poll_interval{0};
    int max_retries{kDefaultMaxRetries};
    std::chrono::milliseconds retry_backoff{kDefaultRetryBackoff};
};

struct RegisterMapping {
    Metric metric{Metric::kTemperature};
    std::uint16_t pdu_address{0};  ///< Zero-based, already converted from the config convention.
    std::uint8_t function_code{3};
    RegisterLayout layout;
    std::optional<double> valid_min;
    std::optional<double> valid_max;
};

struct Thresholds {
    std::optional<double> warning_low;
    std::optional<double> warning_high;
    std::optional<double> critical_low;
    std::optional<double> critical_high;
};

struct AnomalySettings {
    std::size_t window_size{kDefaultAnomalyWindow};
    double z_score_threshold{kDefaultZScoreThreshold};
};

enum class Direction { kHigh, kLow };

struct DiagnosisCondition {
    Metric metric{Metric::kTemperature};
    Direction direction{Direction::kHigh};
};

struct DiagnosisRule {
    std::string id;
    std::string likely_cause;
    std::string recommended_inspection;
    std::chrono::seconds window{kDefaultRuleWindow};
    std::vector<DiagnosisCondition> conditions;
};

enum class ProvenanceOrigin { kManual, kAiMapping };

struct Provenance {
    ProvenanceOrigin origin{ProvenanceOrigin::kManual};
    std::string proposal_id;
    std::string approved_by;
    std::string approved_at;
};

/// A fully validated machine description. Only the loader creates these.
struct MachineConfig {
    std::string machine_id;
    std::string name;
    ConnectionSettings connection;
    std::vector<RegisterMapping> registers;
    std::map<Metric, Thresholds> thresholds;
    AnomalySettings anomaly;
    std::vector<DiagnosisRule> diagnosis_rules;
    Provenance provenance;
};

struct ConfigIssue {
    std::string path;     ///< For example "registers[2].address".
    std::string message;  ///< Human readable, names the offending value or limit.
};

struct ParseResult {
    /// Set only when `issues` is empty.
    std::optional<MachineConfig> config;
    std::vector<ConfigIssue> issues;

    [[nodiscard]] bool ok() const noexcept {
        return config.has_value() && issues.empty();
    }
};

/// Validate a machine config document (contracts/schemas/machine-config.v1.schema.json) and apply
/// the cross-field rules the schema cannot express (overlapping registers, address ranges per
/// convention, approval of AI-proposed mappings). `host_override` replaces connection.host.
[[nodiscard]] ParseResult
parse_machine_config(const nlohmann::json& document,
                     const std::optional<std::string>& host_override = {});

[[nodiscard]] ParseResult
load_machine_config_file(const std::filesystem::path& path,
                         const std::optional<std::string>& host_override = {});

struct LoadedMachineFile {
    std::filesystem::path path;
    ParseResult result;
};

struct LoadedDirectory {
    std::vector<LoadedMachineFile> files;
    std::vector<ConfigIssue> directory_issues;

    /// Configs that passed validation. Machines with problems are skipped, never partially used.
    [[nodiscard]] std::vector<MachineConfig> valid_configs() const;
};

/// Load every *.json file in `directory` (sorted by name). Also rejects duplicate machine ids and
/// two machines that share one host, port and unit id.
[[nodiscard]] LoadedDirectory
load_machine_config_directory(const std::filesystem::path& directory,
                              const std::optional<std::string>& host_override = {});

}  // namespace machinaedge
