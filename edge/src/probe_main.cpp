// machinaedge_probe: poll the configured machines and print one JSON object per poll.
// A diagnostic and demo tool; the gateway runtime is a separate executable.
#include "machinaedge/clock.hpp"
#include "machinaedge/libmodbus_transport.hpp"
#include "machinaedge/machine_config.hpp"
#include "machinaedge/poller.hpp"
#include "machinaedge/time_format.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using Json = nlohmann::json;

constexpr int kExitOk = 0;
constexpr int kExitNoSample = 1;
constexpr int kExitUsage = 2;
constexpr int kExitFatal = 3;
constexpr long kMaxCount = 100000;
constexpr long kMaxIntervalMs = 60000;

struct Options {
    std::string config_dir;
    std::optional<std::string> host_override;
    int count{1};
    std::chrono::milliseconds interval{200};
};

std::optional<std::string> environment(const char* name) {
    const char* value = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): read once at startup
    if (value == nullptr || *value == '\0') {
        return std::nullopt;
    }
    return std::string(value);
}

void print_usage() {
    std::cerr << "usage: machinaedge_probe --config-dir DIR [--host HOST] [--count N] "
                 "[--interval-ms MS]\n"
                 "  --config-dir  machine config directory (env MACHINAEDGE_MACHINE_CONFIG_DIR)\n"
                 "  --host        replaces connection.host of every machine (env "
                 "MACHINAEDGE_MODBUS_HOST)\n"
                 "  --count       polls per machine, 1-100000 (default 1)\n"
                 "  --interval-ms pause between rounds, 0-60000 (default 200)\n";
}

std::optional<long> parse_bounded(const std::string& text, long low, long high) {
    try {
        std::size_t used = 0;
        const long value = std::stol(text, &used);
        if (used == text.size() && value >= low && value <= high) {
            return value;
        }
    } catch (const std::exception&) {
        return std::nullopt;
    }
    return std::nullopt;
}

struct OptionArgument {
    std::string name;
    std::string value;
};

bool apply_option(const OptionArgument& argument, Options& options) {
    const std::string& name = argument.name;
    const std::string& value = argument.value;
    if (name == "--config-dir") {
        options.config_dir = value;
        return true;
    }
    if (name == "--host") {
        options.host_override = value;
        return true;
    }
    if (name == "--count") {
        const auto count = parse_bounded(value, 1, kMaxCount);
        options.count = count ? static_cast<int>(*count) : options.count;
        return count.has_value();
    }
    if (name == "--interval-ms") {
        const auto interval = parse_bounded(value, 0, kMaxIntervalMs);
        options.interval = interval ? std::chrono::milliseconds(*interval) : options.interval;
        return interval.has_value();
    }
    return false;
}

std::optional<Options> parse_options(std::span<char*> args) {
    Options options;
    options.config_dir = environment("MACHINAEDGE_MACHINE_CONFIG_DIR").value_or("");
    options.host_override = environment("MACHINAEDGE_MODBUS_HOST");
    for (std::size_t i = 1; i < args.size(); i += 2) {
        const auto pair = args.subspan(i);
        if (pair.size() < 2 || !apply_option({pair.front(), pair.subspan(1).front()}, options)) {
            return std::nullopt;
        }
    }
    if (options.config_dir.empty()) {
        return std::nullopt;
    }
    return options;
}

Json sample_json(const machinaedge::Sample& sample, const machinaedge::LinkStatus& status) {
    Json metrics = Json::object();
    for (const auto& [metric, reading] : sample.readings) {
        metrics.emplace(
            std::string(machinaedge::metric_name(metric)),
            Json{{"value", reading.value},
                 {"unit", machinaedge::canonical_unit(metric)},
                 {"quality", reading.quality == machinaedge::Quality::kGood ? "good" : "suspect"}});
    }
    return {{"machine_id", sample.machine_id},
            {"ok", true},
            {"timestamp", machinaedge::format_utc_timestamp(sample.timestamp)},
            {"state", machinaedge::to_string(status.state)},
            {"metrics", metrics}};
}

Json failure_json(const machinaedge::ModbusError& error, const machinaedge::Poller& poller) {
    return {{"machine_id", poller.config().machine_id},
            {"ok", false},
            {"error", {{"kind", machinaedge::to_string(error.kind)}, {"message", error.message}}},
            {"state", machinaedge::to_string(poller.status().state)},
            {"consecutive_failures", poller.status().consecutive_failures},
            {"next_delay_ms", poller.next_delay().count()}};
}

void report_config_issues(const machinaedge::LoadedDirectory& loaded) {
    for (const auto& issue : loaded.directory_issues) {
        std::cerr << "config: " << issue.path << ": " << issue.message << '\n';
    }
    for (const auto& file : loaded.files) {
        for (const auto& issue : file.result.issues) {
            std::cerr << "config: " << file.path.string() << ": " << issue.path << ": "
                      << issue.message << '\n';
        }
    }
}

int run(int argc, char** argv) {
    machinaedge::ignore_sigpipe();
    const auto options = parse_options(std::span<char*>(argv, static_cast<std::size_t>(argc)));
    if (!options) {
        print_usage();
        return kExitUsage;
    }
    const auto loaded =
        machinaedge::load_machine_config_directory(options->config_dir, options->host_override);
    report_config_issues(loaded);
    std::vector<machinaedge::MachineConfig> configs = loaded.valid_configs();
    if (configs.empty()) {
        std::cerr << "config: no valid machine configs found\n";
        return kExitUsage;
    }

    const machinaedge::SystemClock clock;
    std::vector<machinaedge::Poller> pollers;
    pollers.reserve(configs.size());
    for (machinaedge::MachineConfig& config : configs) {
        auto transport = std::make_unique<machinaedge::LibmodbusTransport>(config.connection);
        pollers.emplace_back(std::move(config), std::move(transport), clock);
    }

    std::vector<bool> produced_sample(pollers.size(), false);
    for (int round = 0; round < options->count; ++round) {
        for (std::size_t i = 0; i < pollers.size(); ++i) {
            machinaedge::Poller& poller = pollers.at(i);
            const auto result = poller.poll_once();
            if (result.ok()) {
                produced_sample.at(i) = true;
                std::cout << sample_json(result.value(), poller.status()).dump() << '\n';
            } else {
                std::cout << failure_json(result.error(), poller).dump() << '\n';
            }
        }
        std::cout.flush();
        if (round + 1 < options->count && options->interval.count() > 0) {
            std::this_thread::sleep_for(options->interval);
        }
    }
    const bool all_ok =
        std::ranges::all_of(produced_sample, [](bool produced) { return produced; });
    return all_ok ? kExitOk : kExitNoSample;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "fatal: " << error.what() << '\n';
        return kExitFatal;
    }
}
