// machinaedge_gateway: poll the machines, detect anomalies, store locally, deliver over MQTT.
// Configuration comes from environment variables (see usage text). Needs no internet.
#include "machinaedge/build_info.hpp"
#include "machinaedge/clock.hpp"
#include "machinaedge/gateway.hpp"
#include "machinaedge/id_generator.hpp"
#include "machinaedge/libmodbus_transport.hpp"
#include "machinaedge/logger.hpp"
#include "machinaedge/machine_config.hpp"
#include "machinaedge/mosquitto_sink.hpp"
#include "machinaedge/storage.hpp"

#include <nlohmann/json.hpp>

#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
namespace {
using machinaedge::LogLevel;
constexpr int kExitOk = 0;
constexpr int kExitUsage = 2;
constexpr int kExitFatal = 3;
constexpr unsigned long kMaxPort = 65535;
constexpr std::string_view kDefaultGatewayId = "gateway-01";
constexpr std::string_view kDefaultConfigDir = "config/machines";
constexpr std::string_view kDefaultDatabase = "data/gateway.db";
void print_usage() {
    std::cerr << "usage: machinaedge_gateway [--version]\n"
                 "environment:\n"
                 "  MACHINAEDGE_GATEWAY_ID           gateway id (default gateway-01)\n"
                 "  MACHINAEDGE_MACHINE_CONFIG_DIR   machine config directory (default "
                 "config/machines)\n"
                 "  MACHINAEDGE_DB_PATH              SQLite file (default data/gateway.db)\n"
                 "  MACHINAEDGE_MODBUS_HOST          replaces connection.host of every machine\n"
                 "  MACHINAEDGE_MQTT_HOST            broker host; unset = run without MQTT\n"
                 "  MACHINAEDGE_MQTT_PORT            broker port (default 1883)\n"
                 "  MACHINAEDGE_MQTT_USERNAME / MACHINAEDGE_MQTT_PASSWORD   broker credentials\n"
                 "  MACHINAEDGE_MAX_DATABASE_BYTES   database size limit, 0 = none (default 0)\n"
                 "  MACHINAEDGE_LOG_LEVEL            debug, info, warn or error (default info)\n";
}
std::optional<std::string> environment(const char* name) {
    const char* value = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): read at startup only
    if (value == nullptr || *value == '\0') {
        return std::nullopt;
    }
    return std::string(value);
}
std::string environment_or(const char* name, std::string_view fallback) {
    return environment(name).value_or(std::string(fallback));
}
std::optional<unsigned long> parse_unsigned(const std::string& text, unsigned long maximum) {
    try {
        std::size_t used = 0;
        const unsigned long value = std::stoul(text, &used);
        if (used != text.size() || text.front() == '-' || value > maximum) {
            return std::nullopt;
        }
        return value;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}
std::optional<LogLevel> parse_log_level(std::string_view text) {
    for (const LogLevel level :
         {LogLevel::kDebug, LogLevel::kInfo, LogLevel::kWarn, LogLevel::kError}) {
        if (machinaedge::to_string(level) == text) {
            return level;
        }
    }
    return std::nullopt;
}
struct Settings {
    std::string gateway_id;
    std::filesystem::path config_dir;
    std::filesystem::path database;
    std::optional<std::string> modbus_host;
    std::optional<machinaedge::MqttOptions> mqtt;
    std::uint64_t max_database_bytes{0};
    LogLevel log_level{LogLevel::kInfo};
};
/// Returns an error text when a variable has an invalid value.
std::optional<std::string> read_settings(Settings& settings) {
    settings.gateway_id = environment_or("MACHINAEDGE_GATEWAY_ID", kDefaultGatewayId);
    settings.config_dir = environment_or("MACHINAEDGE_MACHINE_CONFIG_DIR", kDefaultConfigDir);
    settings.database = environment_or("MACHINAEDGE_DB_PATH", kDefaultDatabase);
    settings.modbus_host = environment("MACHINAEDGE_MODBUS_HOST");
    if (const auto level = environment("MACHINAEDGE_LOG_LEVEL")) {
        const auto parsed = parse_log_level(*level);
        if (!parsed) {
            return "MACHINAEDGE_LOG_LEVEL must be debug, info, warn or error";
        }
        settings.log_level = *parsed;
    }
    if (const auto limit = environment("MACHINAEDGE_MAX_DATABASE_BYTES")) {
        const auto parsed = parse_unsigned(*limit, UINT64_MAX);
        if (!parsed) {
            return "MACHINAEDGE_MAX_DATABASE_BYTES must be a non-negative integer";
        }
        settings.max_database_bytes = *parsed;
    }
    if (const auto host = environment("MACHINAEDGE_MQTT_HOST")) {
        machinaedge::MqttOptions mqtt;
        mqtt.host = *host;
        if (const auto port = environment("MACHINAEDGE_MQTT_PORT")) {
            const auto parsed = parse_unsigned(*port, kMaxPort);
            if (!parsed || *parsed == 0) {
                return "MACHINAEDGE_MQTT_PORT must be 1-65535";
            }
            mqtt.port = static_cast<std::uint16_t>(*parsed);
        }
        mqtt.client_id = "machinaedge-" + settings.gateway_id;
        mqtt.username = environment("MACHINAEDGE_MQTT_USERNAME");
        mqtt.password = environment("MACHINAEDGE_MQTT_PASSWORD");
        settings.mqtt = std::move(mqtt);
    }
    return std::nullopt;
}
void log_config_problems(machinaedge::Logger& logger,
                         const machinaedge::LoadedDirectory& directory) {
    for (const auto& issue : directory.directory_issues) {
        logger.log(LogLevel::kError, "config_rejected",
                   {{"path", issue.path}, {"problem", issue.message}});
    }
    for (const auto& file : directory.files) {
        for (const auto& issue : file.result.issues) {
            logger.log(
                LogLevel::kError, "config_rejected",
                {{"file", file.path.string()}, {"path", issue.path}, {"problem", issue.message}});
        }
    }
}
}  // namespace
namespace {
int run(int argc, char** argv) {
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    for (const char* arg : args.subspan(args.empty() ? 0 : 1)) {
        if (std::string_view(arg) == "--version") {
            std::cout << "machinaedge-gateway " << machinaedge::version() << '\n';
            return kExitOk;
        }
        print_usage();
        return kExitUsage;
    }
    // Block the stop signals in every thread; the main thread waits for them below with sigwait.
    sigset_t stop_signals{};
    sigemptyset(&stop_signals);
    sigaddset(&stop_signals, SIGINT);
    sigaddset(&stop_signals, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &stop_signals, nullptr);
    machinaedge::ignore_sigpipe();
    const machinaedge::SystemClock clock;
    machinaedge::Logger logger(std::cerr, clock);
    machinaedge::RandomUuidGenerator ids;
    Settings settings;
    if (const auto problem = read_settings(settings)) {
        logger.log(LogLevel::kError, "invalid_environment", {{"problem", *problem}});
        return kExitUsage;
    }
    logger.set_minimum(settings.log_level);
    const auto directory =
        machinaedge::load_machine_config_directory(settings.config_dir, settings.modbus_host);
    log_config_problems(logger, directory);
    const std::vector<machinaedge::MachineConfig> configs = directory.valid_configs();
    if (configs.empty()) {
        logger.log(LogLevel::kError, "no_valid_machine_config",
                   {{"dir", settings.config_dir.string()}});
        return kExitFatal;
    }
    std::error_code ignored;
    if (settings.database.has_parent_path()) {
        std::filesystem::create_directories(settings.database.parent_path(), ignored);
    }
    machinaedge::StorageOptions storage_options;
    storage_options.gateway_id = settings.gateway_id;
    storage_options.max_database_bytes = settings.max_database_bytes;
    auto storage = machinaedge::Storage::open(settings.database, storage_options, clock, ids);
    if (!storage.ok()) {
        logger.log(LogLevel::kError, "storage_open_failed",
                   {{"path", settings.database.string()}, {"error", storage.error().message}});
        return kExitFatal;
    }
    auto database = std::move(storage).take_value();
    std::unique_ptr<machinaedge::MosquittoSink> sink;
    if (settings.mqtt) {
        std::string error;
        sink = machinaedge::MosquittoSink::start(*settings.mqtt, clock, error);
        if (!sink) {
            logger.log(LogLevel::kError, "mqtt_start_failed", {{"error", error}});
            return kExitFatal;
        }
    } else {
        logger.log(LogLevel::kWarn, "mqtt_disabled",
                   {{"hint", "set MACHINAEDGE_MQTT_HOST to deliver messages"}});
    }
    machinaedge::Gateway gateway(settings.gateway_id, *database, sink.get(), clock, logger);
    for (const machinaedge::MachineConfig& config : configs) {
        gateway.add_machine(std::make_unique<machinaedge::MachineWorker>(
            config, std::make_unique<machinaedge::LibmodbusTransport>(config.connection), *database,
            ids, clock, logger));
    }
    gateway.start();
    int received = 0;
    sigwait(&stop_signals, &received);
    logger.log(LogLevel::kInfo, "shutdown_requested", {{"signal", received}});
    gateway.stop();
    return kExitOk;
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
