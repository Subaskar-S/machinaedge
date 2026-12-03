#include "machinaedge/machine_config.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "test_support.hpp"

namespace {

using machinaedge::ConfigIssue;
using machinaedge::ParseResult;
using machinaedge::testing::read_json;
using machinaedge::testing::repo_path;
using Json = nlohmann::json;

Json valid_config() {
    return read_json(repo_path("contracts/examples/valid/machine-config.manual-pdu.json"));
}

bool has_issue_at(const ParseResult& result, const std::string& path) {
    return std::ranges::any_of(result.issues,
                               [&](const ConfigIssue& issue) { return issue.path == path; });
}

std::string describe(const ParseResult& result) {
    std::string text;
    for (const ConfigIssue& issue : result.issues) {
        text += "\n  " + issue.path + ": " + issue.message;
    }
    return text;
}

ParseResult parse_mutated(const std::function<void(Json&)>& mutate) {
    Json document = valid_config();
    mutate(document);
    return machinaedge::parse_machine_config(document);
}

// ---------------------------------------------------------------- shared contract files

TEST(MachineConfig, EveryValidContractExampleLoads) {
    const auto directory = repo_path("contracts/examples/valid");
    int checked = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        const std::string name = entry.path().filename().string();
        if (!name.starts_with("machine-config.")) {
            continue;
        }
        const ParseResult result = machinaedge::load_machine_config_file(entry.path());
        EXPECT_TRUE(result.ok()) << name << describe(result);
        ++checked;
    }
    EXPECT_GE(checked, 2);
}

TEST(MachineConfig, EveryInvalidContractExampleIsRejected) {
    const auto directory = repo_path("contracts/examples/invalid");
    int checked = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        const std::string name = entry.path().filename().string();
        if (!name.starts_with("machine-config.")) {
            continue;
        }
        const ParseResult result = machinaedge::load_machine_config_file(entry.path());
        EXPECT_FALSE(result.ok()) << name << " was accepted";
        EXPECT_FALSE(result.issues.empty()) << name;
        ++checked;
    }
    EXPECT_GE(checked, 8);
}

TEST(MachineConfig, ShippedConfigDirectoryLoadsBothSimulatedMachines) {
    const auto loaded = machinaedge::load_machine_config_directory(repo_path("config/machines"));
    ASSERT_TRUE(loaded.directory_issues.empty());
    for (const auto& file : loaded.files) {
        EXPECT_TRUE(file.result.ok()) << file.path << describe(file.result);
    }
    const auto configs = loaded.valid_configs();
    ASSERT_EQ(configs.size(), 2U);
    EXPECT_EQ(configs.at(0).machine_id, "legacy-press-02");
    EXPECT_EQ(configs.at(1).machine_id, "machine-01");
}

// ---------------------------------------------------------------- decoded content

TEST(MachineConfig, ModiconAddressesAreConvertedToPduAndLayoutIsDecoded) {
    const ParseResult result =
        machinaedge::load_machine_config_file(repo_path("config/machines/legacy-press-02.json"));
    ASSERT_TRUE(result.ok()) << describe(result);
    const auto& config = *result.config;
    EXPECT_EQ(config.connection.unit_id, 3);
    ASSERT_EQ(config.registers.size(), 4U);
    EXPECT_EQ(config.registers.at(0).metric, machinaedge::Metric::kTemperature);
    EXPECT_EQ(config.registers.at(0).pdu_address, 0);  // 40001
    EXPECT_EQ(config.registers.at(1).pdu_address, 2);  // 40003
    EXPECT_EQ(config.registers.at(3).pdu_address, 6);  // 40007
    EXPECT_EQ(config.registers.at(0).layout.data_type, machinaedge::DataType::kFloat32);
    EXPECT_EQ(config.registers.at(0).layout.word_order, machinaedge::Order::kLittle);
}

TEST(MachineConfig, ScaleThresholdsAndRulesAreLoaded) {
    const ParseResult result = machinaedge::parse_machine_config(valid_config());
    ASSERT_TRUE(result.ok()) << describe(result);
    const auto& config = *result.config;
    EXPECT_DOUBLE_EQ(config.registers.at(0).layout.scale, 0.1);
    EXPECT_DOUBLE_EQ(*config.thresholds.at(machinaedge::Metric::kTemperature).critical_high, 85.0);
    ASSERT_FALSE(config.diagnosis_rules.empty());
    EXPECT_EQ(config.diagnosis_rules.at(0).id, "bearing_wear");
    EXPECT_EQ(config.diagnosis_rules.at(0).conditions.size(), 3U);
}

TEST(MachineConfig, HostOverrideReplacesConfiguredHost) {
    const ParseResult result =
        machinaedge::parse_machine_config(valid_config(), std::string("127.0.0.1"));
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.config->connection.host, "127.0.0.1");
    const ParseResult empty_override =
        machinaedge::parse_machine_config(valid_config(), std::string(""));
    EXPECT_EQ(empty_override.config->connection.host, "simulator");
}

// ---------------------------------------------------------------- rejection rules

TEST(MachineConfig, RejectsNonObjectAndUnknownFields) {
    EXPECT_FALSE(machinaedge::parse_machine_config(Json::array()).ok());
    const auto result = parse_mutated([](Json& d) { d["status"] = "NORMAL"; });
    EXPECT_TRUE(has_issue_at(result, "status")) << describe(result);
    const auto nested = parse_mutated([](Json& d) { d["connection"]["extra"] = 1; });
    EXPECT_TRUE(has_issue_at(nested, "connection.extra")) << describe(nested);
}

TEST(MachineConfig, RejectsUnsupportedSchemaVersion) {
    const auto result = parse_mutated([](Json& d) { d["schema_version"] = "2.0"; });
    EXPECT_TRUE(has_issue_at(result, "schema_version"));
}

TEST(MachineConfig, RejectsBadIdentifiers) {
    for (const char* bad : {"Machine-01", "m", "-machine", "machine_01", "machine 01"}) {
        const auto result = parse_mutated([&](Json& d) { d["machine_id"] = bad; });
        EXPECT_TRUE(has_issue_at(result, "machine_id")) << bad;
    }
}

TEST(MachineConfig, RejectsConnectionValuesOutsideTheirLimits) {
    struct Case {
        const char* key;
        Json value;
    };
    const std::vector<Case> cases{{"port", 0},
                                  {"port", 70000},
                                  {"unit_id", 248},
                                  {"timeout_ms", 99},
                                  {"poll_interval_ms", 60001},
                                  {"max_retries", 101},
                                  {"retry_backoff_ms", 50},
                                  {"host", ""},
                                  {"port", "5020"},
                                  {"port", 5020.5}};
    for (const Case& c : cases) {
        const auto result = parse_mutated([&](Json& d) { d["connection"][c.key] = c.value; });
        EXPECT_TRUE(has_issue_at(result, std::string("connection.") + c.key))
            << c.key << " " << c.value;
    }
}

TEST(MachineConfig, RejectsMissingRequiredFields) {
    for (const char* key :
         {"machine_id", "name", "connection", "address_convention", "registers", "provenance"}) {
        const auto result = parse_mutated([&](Json& d) { d.erase(key); });
        EXPECT_FALSE(result.ok()) << key;
        EXPECT_TRUE(has_issue_at(result, key)) << key << describe(result);
    }
}

TEST(MachineConfig, RejectsZeroScaleAndUnknownDataType) {
    const auto zero = parse_mutated([](Json& d) { d["registers"][0]["scale"] = 0; });
    EXPECT_TRUE(has_issue_at(zero, "registers[0].scale"));
    const auto type = parse_mutated([](Json& d) { d["registers"][0]["data_type"] = "double"; });
    EXPECT_TRUE(has_issue_at(type, "registers[0].data_type"));
}

TEST(MachineConfig, RejectsAUnitThatIsNotTheMetricsCanonicalUnit) {
    const auto result = parse_mutated([](Json& d) { d["registers"][0]["unit"] = "bar"; });
    EXPECT_TRUE(has_issue_at(result, "registers[0].unit")) << describe(result);
}

TEST(MachineConfig, RejectsWriteFunctionCodes) {
    for (const int code : {1, 5, 6, 16}) {
        const auto result =
            parse_mutated([&](Json& d) { d["registers"][0]["function_code"] = code; });
        EXPECT_TRUE(has_issue_at(result, "registers[0].function_code")) << code;
    }
}

TEST(MachineConfig, RejectsOverlappingAndDuplicateRegisters) {
    const auto overlap = parse_mutated([](Json& d) {
        d["registers"][0]["data_type"] = "uint32";  // registers 0-1 now overlap register 1
    });
    EXPECT_TRUE(has_issue_at(overlap, "registers[1].address")) << describe(overlap);
    const auto duplicate = parse_mutated([](Json& d) {
        d["registers"][1]["name"] = "temperature";
        d["registers"][1]["unit"] = "celsius";
    });
    EXPECT_TRUE(has_issue_at(duplicate, "registers[1].name")) << describe(duplicate);
}

TEST(MachineConfig, SameAddressWithDifferentFunctionCodesIsNotAnOverlap) {
    const auto result = parse_mutated([](Json& d) {
        d["registers"][1]["address"] = 0;
        d["registers"][1]["function_code"] = 4;
    });
    EXPECT_TRUE(result.ok()) << describe(result);
}

TEST(MachineConfig, RequiresTheFourTelemetryMetrics) {
    for (const char* metric : {"temperature", "vibration", "pressure", "motor_speed"}) {
        const auto result = parse_mutated([&](Json& d) {
            Json kept = Json::array();
            for (const Json& entry : d["registers"]) {
                if (entry.at("name") != metric) {
                    kept.push_back(entry);
                }
            }
            d["registers"] = kept;
        });
        EXPECT_TRUE(has_issue_at(result, "registers")) << metric << describe(result);
    }
}

TEST(MachineConfig, AddressRangeDependsOnTheDeclaredConvention) {
    const auto pdu_too_big = parse_mutated([](Json& d) { d["registers"][0]["address"] = 65536; });
    EXPECT_TRUE(has_issue_at(pdu_too_big, "registers[0].address"));
    const auto past_end = parse_mutated([](Json& d) {
        d["registers"][0]["address"] = 65535;
        d["registers"][0]["data_type"] = "uint32";
    });
    EXPECT_TRUE(has_issue_at(past_end, "registers[0].address")) << describe(past_end);
    // 40001 is a valid Modicon reference but PDU address 40001 is also fine; 40000 is not Modicon.
    const auto modicon_low = parse_mutated([](Json& d) {
        d["address_convention"] = "modicon_4xxxx";
        d["registers"][0]["address"] = 40000;
    });
    EXPECT_TRUE(has_issue_at(modicon_low, "registers[0].address")) << describe(modicon_low);
}

TEST(MachineConfig, ModiconAddressesRequireHoldingRegisterFunctionCode) {
    const auto result = parse_mutated([](Json& d) {
        d["address_convention"] = "modicon_4xxxx";
        for (std::size_t i = 0; i < d["registers"].size(); ++i) {
            d["registers"][i]["address"] = 40001 + i;
        }
        d["registers"][0]["function_code"] = 4;
    });
    EXPECT_TRUE(has_issue_at(result, "registers[0].function_code")) << describe(result);
}

TEST(MachineConfig, RejectsInconsistentValidRangeAndThresholds) {
    const auto range = parse_mutated([](Json& d) {
        d["registers"][0]["valid_min"] = 100;
        d["registers"][0]["valid_max"] = 0;
    });
    EXPECT_TRUE(has_issue_at(range, "registers[0].valid_min"));
    const auto order = parse_mutated([](Json& d) {
        d["thresholds"]["temperature"] = {{"warning_high", 90}, {"critical_high", 80}};
    });
    EXPECT_TRUE(has_issue_at(order, "thresholds.temperature")) << describe(order);
    const auto crossed = parse_mutated([](Json& d) {
        d["thresholds"]["temperature"] = {{"warning_low", 90}, {"warning_high", 80}};
    });
    EXPECT_TRUE(has_issue_at(crossed, "thresholds.temperature")) << describe(crossed);
    const auto unmapped = parse_mutated([](Json& d) {
        d["registers"].erase(4);  // current is no longer mapped
        d["thresholds"]["current"] = {{"warning_high", 10}};
    });
    EXPECT_TRUE(has_issue_at(unmapped, "thresholds.current")) << describe(unmapped);
}

TEST(MachineConfig, RejectsInvalidAnomalySettings) {
    EXPECT_TRUE(has_issue_at(parse_mutated([](Json& d) { d["anomaly"]["window_size"] = 5; }),
                             "anomaly.window_size"));
    EXPECT_TRUE(has_issue_at(parse_mutated([](Json& d) { d["anomaly"]["z_score_threshold"] = 0; }),
                             "anomaly.z_score_threshold"));
}

TEST(MachineConfig, DiagnosisRulesNeedTwoDistinctMappedConditions) {
    const auto single = parse_mutated([](Json& d) {
        d["diagnosis_rules"][0]["conditions"] =
            Json::array({{{"metric", "vibration"}, {"direction", "high"}}});
    });
    EXPECT_TRUE(has_issue_at(single, "diagnosis_rules[0].conditions")) << describe(single);
    const auto twice = parse_mutated([](Json& d) {
        d["diagnosis_rules"][0]["conditions"] =
            Json::array({{{"metric", "vibration"}, {"direction", "high"}},
                         {{"metric", "vibration"}, {"direction", "low"}}});
    });
    EXPECT_TRUE(has_issue_at(twice, "diagnosis_rules[0].conditions[1].metric")) << describe(twice);
    const auto direction = parse_mutated(
        [](Json& d) { d["diagnosis_rules"][0]["conditions"][0]["direction"] = "up"; });
    EXPECT_TRUE(has_issue_at(direction, "diagnosis_rules[0].conditions[0].direction"));
    const auto duplicate_id =
        parse_mutated([](Json& d) { d["diagnosis_rules"].push_back(d["diagnosis_rules"][0]); });
    EXPECT_TRUE(has_issue_at(duplicate_id, "diagnosis_rules")) << describe(duplicate_id);
}

// ---------------------------------------------------------------- approval (P9)

Json ai_config(bool approved) {
    Json document =
        read_json(repo_path("contracts/examples/valid/machine-config.ai-approved-modicon.json"));
    if (!approved) {
        document["provenance"].erase("approved_by");
        document["provenance"].erase("approved_at");
    }
    return document;
}

TEST(MachineConfig, P9_AiProposedConfigIsOnlyActiveWithRecordedApproval) {
    EXPECT_TRUE(machinaedge::parse_machine_config(ai_config(true)).ok());
    const auto unapproved = machinaedge::parse_machine_config(ai_config(false));
    EXPECT_FALSE(unapproved.ok());
    EXPECT_TRUE(has_issue_at(unapproved, "provenance.approved_by")) << describe(unapproved);
    EXPECT_TRUE(has_issue_at(unapproved, "provenance.approved_at"));
    EXPECT_FALSE(unapproved.config.has_value());
}

TEST(MachineConfig, P9_ApprovalFieldsMustBeWellFormed) {
    for (const char* bad :
         {"2026-12-04T09:00:00+05:30", "2026-12-04 09:00:00Z", "yesterday", "2026-13-04T09:00:00Z",
          "2026-12-04T25:00:00Z", "2026-12-04T09:00:00.1234567Z"}) {
        Json document = ai_config(true);
        document["provenance"]["approved_at"] = bad;
        EXPECT_FALSE(machinaedge::parse_machine_config(document).ok()) << bad;
    }
    Json bad_uuid = ai_config(true);
    bad_uuid["provenance"]["proposal_id"] = "not-a-uuid";
    EXPECT_FALSE(machinaedge::parse_machine_config(bad_uuid).ok());
    Json fractional = ai_config(true);
    fractional["provenance"]["approved_at"] = "2026-12-04T09:00:00.250Z";
    EXPECT_TRUE(machinaedge::parse_machine_config(fractional).ok());
}

// ---------------------------------------------------------------- files and directories

class ScratchDirectory {
  public:
    ScratchDirectory() : path_(std::filesystem::temp_directory_path() / unique_name()) {
        std::filesystem::create_directories(path_);
    }
    ScratchDirectory(const ScratchDirectory&) = delete;
    ScratchDirectory& operator=(const ScratchDirectory&) = delete;
    ScratchDirectory(ScratchDirectory&&) = delete;
    ScratchDirectory& operator=(ScratchDirectory&&) = delete;
    ~ScratchDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    [[nodiscard]] const std::filesystem::path& path() const {
        return path_;
    }
    void write(const std::string& name, const std::string& text) const {
        std::ofstream(path_ / name) << text;
    }

  private:
    static std::string unique_name() {
        static std::atomic<int> counter{0};
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        return "machinaedge-config-test-" + std::to_string(ticks) + "-" +
               std::to_string(counter.fetch_add(1));
    }

    std::filesystem::path path_;
};

TEST(MachineConfigFiles, MissingAndMalformedFilesAreReportedNotThrown) {
    const ScratchDirectory scratch;
    EXPECT_FALSE(machinaedge::load_machine_config_file(scratch.path() / "missing.json").ok());
    scratch.write("broken.json", "{ not json");
    const auto broken = machinaedge::load_machine_config_file(scratch.path() / "broken.json");
    EXPECT_FALSE(broken.ok());
    EXPECT_EQ(broken.issues.at(0).message, "is not valid JSON");
}

TEST(MachineConfigFiles, OneBadFileDoesNotStopTheOthers) {
    const ScratchDirectory scratch;
    scratch.write("a-good.json", valid_config().dump());
    scratch.write("b-bad.json", "[]");
    scratch.write("ignored.txt", "not a config");
    const auto loaded = machinaedge::load_machine_config_directory(scratch.path());
    ASSERT_EQ(loaded.files.size(), 2U);
    EXPECT_TRUE(loaded.files.at(0).result.ok());
    EXPECT_FALSE(loaded.files.at(1).result.ok());
    EXPECT_EQ(loaded.valid_configs().size(), 1U);
}

TEST(MachineConfigFiles, DuplicateMachineIdsAndEndpointsAreRejected) {
    const ScratchDirectory scratch;
    scratch.write("a.json", valid_config().dump());
    scratch.write("b.json", valid_config().dump());  // same id and same host/port/unit
    const auto loaded = machinaedge::load_machine_config_directory(scratch.path());
    ASSERT_EQ(loaded.files.size(), 2U);
    EXPECT_TRUE(loaded.files.at(0).result.ok());
    EXPECT_FALSE(loaded.files.at(1).result.ok());
    EXPECT_TRUE(has_issue_at(loaded.files.at(1).result, "machine_id"));
    EXPECT_TRUE(has_issue_at(loaded.files.at(1).result, "connection"));
    EXPECT_EQ(loaded.valid_configs().size(), 1U);
}

TEST(MachineConfigFiles, MissingDirectoryIsReported) {
    const auto loaded = machinaedge::load_machine_config_directory("/definitely/not/here");
    EXPECT_FALSE(loaded.directory_issues.empty());
    EXPECT_TRUE(loaded.valid_configs().empty());
}

}  // namespace
