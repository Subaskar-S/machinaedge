#include "machinaedge/gateway.hpp"
#include "machinaedge/machine_worker.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <deque>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "fake_sink.hpp"
#include "fake_transport.hpp"
#include "storage_test_support.hpp"
#include "test_support.hpp"
namespace {
using namespace machinaedge;           // NOLINT(google-build-using-namespace)
using namespace machinaedge::testing;  // NOLINT(google-build-using-namespace)
using namespace std::chrono_literals;
using Json = nlohmann::json;
ModbusError timeout_error() {
    return {ErrorKind::kTimeout, 0, "scripted timeout"};
}
class WorkerTest : public ::testing::Test {
  protected:
    void SetUp() override {
        auto opened = Storage::open(scratch.file("gateway.db"), default_options(), clock, ids);
        ASSERT_TRUE(opened.ok());
        storage = std::move(opened).take_value();
        auto owned = std::make_unique<FakeTransport>();
        transport = owned.get();
        set_compressor(652, 210, 450, 1450, 84, 2300);
        worker = std::make_unique<MachineWorker>(
            load_machine_config_file(repo_path("config/machines/machine-01.json")).config.value(),
            std::move(owned), *storage, ids, clock, logger);
    }
    void set_compressor(std::uint16_t temperature, std::uint16_t vibration, std::uint16_t pressure,
                        std::uint16_t speed, std::uint16_t current, std::uint16_t voltage) const {
        const std::vector<std::uint16_t> values{temperature, vibration, pressure,
                                                speed,       current,   voltage};
        for (std::uint16_t i = 0; i < values.size(); ++i) {
            transport->set_register(ReadFunction::kHoldingRegisters, i, values.at(i));
        }
    }
    [[nodiscard]] RawDatabase raw() const {
        return RawDatabase(scratch.file("gateway.db"));
    }
    [[nodiscard]] std::vector<Json> log_lines() const {
        std::vector<Json> lines;
        std::istringstream in(log_output.str());
        for (std::string line; std::getline(in, line);) {
            lines.push_back(Json::parse(line));
        }
        return lines;
    }
    [[nodiscard]] int count_log(const std::string& event) const {
        int count = 0;
        for (const Json& line : log_lines()) {
            count += line.at("event") == event ? 1 : 0;
        }
        return count;
    }
    ScratchDirectory scratch;
    ManualClock clock;
    SequentialIds ids;
    std::ostringstream log_output;
    Logger logger{log_output, clock, LogLevel::kDebug};
    std::unique_ptr<Storage> storage;
    FakeTransport* transport{nullptr};
    std::unique_ptr<MachineWorker> worker;
};
TEST_F(WorkerTest, ReportsPollToCommitLatencyEveryFewHundredCycles) {
    for (std::size_t cycle = 0; cycle + 1 < kLatencyReportEvery; ++cycle) {
        (void)worker->step();
        clock.advance(1s);
    }
    EXPECT_EQ(count_log("poll_to_commit_latency"), 0);
    (void)worker->step();
    ASSERT_EQ(count_log("poll_to_commit_latency"), 1);
    for (const Json& line : log_lines()) {
        if (line.at("event") != "poll_to_commit_latency") {
            continue;
        }
        EXPECT_EQ(line.at("machine_id"), "machine-01");
        EXPECT_EQ(line.at("samples").get<std::size_t>(), kLatencyReportEvery);
        EXPECT_LE(line.at("p50_us").get<std::int64_t>(), line.at("p99_us").get<std::int64_t>());
        EXPECT_LE(line.at("p99_us").get<std::int64_t>(), line.at("max_us").get<std::int64_t>());
    }
}
TEST_F(WorkerTest, ASuccessfulPollStoresTelemetryAndReturnsThePollInterval) {
    EXPECT_EQ(worker->step(), 1000ms);
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM telemetry"), 1);
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM anomalies"), 0);
    EXPECT_EQ(worker->link_report().link.state, LinkState::kConnected);
    EXPECT_EQ(worker->link_report().machine_id, "machine-01");
}
TEST_F(WorkerTest, AnAnomalyIsStoredWithItsSampleInOneTransactionAndLogged) {
    set_compressor(900, 210, 450, 1450, 84, 2300);  // temperature 90 C: above the critical limit
    (void)worker->step();
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM anomalies"), 1);
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM outbox"), 2);  // telemetry + anomaly
    EXPECT_EQ(count_log("anomaly"), 1);
    (void)worker->step();  // same excursion: still one event
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM anomalies"), 1);
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM telemetry"), 2);
}
TEST_F(WorkerTest, AFailedPollStoresNoSampleAndBacksOff) {
    transport->fail_next_reads({timeout_error()});
    EXPECT_EQ(worker->step(), 500ms);  // retry_backoff after the first failure
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM telemetry"), 0);
    EXPECT_EQ(worker->link_report().link.state, LinkState::kDegraded);
    EXPECT_EQ(worker->link_report().link.consecutive_failures, 1);
    EXPECT_EQ(count_log("poll_failed"), 1);
}
// Requirement 5.5 end to end: silence gives stale_data, then communication_loss, each stored and
// queued for delivery once, and neither is a "sample".
TEST_F(WorkerTest, AnOutageStoresStaleDataAndCommunicationLossOnceEach) {
    (void)worker->step();  // one good sample at t0
    for (int i = 0; i < 10; ++i) {
        transport->fail_next_reads({timeout_error()});
        clock.advance(1000ms);
        (void)worker->step();
    }
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM anomalies WHERE payload_json LIKE "
                            "'%\"stale_data\"%'"),
              1);
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM anomalies WHERE payload_json LIKE "
                            "'%\"communication_loss\"%'"),
              1);
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM telemetry"), 1);
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM outbox"), 3);
    EXPECT_EQ(worker->link_report().link.state, LinkState::kDisconnected);
    EXPECT_LE(count_log("poll_failed"), 3);  // the first failure and the state changes, no flood
}
TEST_F(WorkerTest, RecoveryAfterAnOutageStoresSamplesAgainAndRearmsTheEvents) {
    (void)worker->step();
    for (int i = 0; i < 6; ++i) {
        transport->fail_next_reads({timeout_error()});
        clock.advance(1000ms);
        (void)worker->step();
    }
    clock.advance(1000ms);
    EXPECT_EQ(worker->step(), 1000ms);  // reads succeed again
    EXPECT_EQ(worker->link_report().link.state, LinkState::kConnected);
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM telemetry"), 2);
    EXPECT_GE(count_log("machine_link"), 2);  // connected, ... , connected again
}
TEST_F(WorkerTest, AStorageFailureIsLoggedAndPollingContinues) {
    StorageOptions tiny = default_options();
    tiny.max_database_bytes = std::uint64_t{64} * 1024;  // fills up after a few dozen samples
    ScratchDirectory other;
    auto small = Storage::open(other.file("small.db"), tiny, clock, ids);
    ASSERT_TRUE(small.ok());
    auto small_storage = std::move(small).take_value();
    auto owned = std::make_unique<FakeTransport>();
    for (std::uint16_t i = 0; i < 6; ++i) {
        owned->set_register(ReadFunction::kHoldingRegisters, i, 100);
    }
    MachineWorker filling(
        load_machine_config_file(repo_path("config/machines/machine-01.json")).config.value(),
        std::move(owned), *small_storage, ids, clock, logger);
    for (int i = 0; i < 5000 && small_storage->status().state != StorageState::kFailed; ++i) {
        clock.advance(1ms);
        (void)filling.step();
    }
    ASSERT_EQ(small_storage->status().state, StorageState::kFailed);
    EXPECT_GE(count_log("storage_write_failed"), 1);
    const int before = count_log("storage_write_failed");
    EXPECT_EQ(filling.step(), 1000ms);  // still polling: no throw, no stop
    EXPECT_EQ(filling.link_report().link.state, LinkState::kConnected);
    EXPECT_GT(count_log("storage_write_failed"), before);
}
TEST_F(WorkerTest, AFailureToStoreLinkEventsIsLoggedToo) {
    StorageOptions tiny = default_options();
    tiny.max_database_bytes = std::uint64_t{64} * 1024;
    ScratchDirectory other;
    auto small_storage = Storage::open(other.file("small.db"), tiny, clock, ids).take_value();
    auto owned = std::make_unique<FakeTransport>();
    FakeTransport* fake = owned.get();
    for (std::uint16_t i = 0; i < 6; ++i) {
        fake->set_register(ReadFunction::kHoldingRegisters, i, 100);
    }
    MachineWorker worker_on_full_disk(
        load_machine_config_file(repo_path("config/machines/machine-01.json")).config.value(),
        std::move(owned), *small_storage, ids, clock, logger);
    for (int i = 0; i < 5000 && small_storage->status().state != StorageState::kFailed; ++i) {
        clock.advance(1ms);
        (void)worker_on_full_disk.step();
    }
    ASSERT_EQ(small_storage->status().state, StorageState::kFailed);
    std::deque<ModbusError> failures(10, timeout_error());
    fake->fail_next_reads(failures);
    for (int i = 0; i < 10; ++i) {
        clock.advance(1000ms);
        (void)worker_on_full_disk.step();  // silence long enough for stale data and loss events
    }
    bool link_event_failure_logged = false;
    for (const Json& line : log_lines()) {
        link_event_failure_logged =
            link_event_failure_logged ||
            (line.at("event") == "storage_write_failed" && line.at("what") == "link events");
    }
    EXPECT_TRUE(link_event_failure_logged);
}
TEST_F(WorkerTest, TheLogLevelCanBeChangedAtRunTime) {
    logger.log(LogLevel::kDebug, "hidden_at_first");
    logger.set_minimum(LogLevel::kWarn);
    logger.log(LogLevel::kInfo, "hidden_now");
    logger.log(LogLevel::kWarn, "shown");
    EXPECT_EQ(count_log("hidden_now"), 0);
    EXPECT_EQ(count_log("shown"), 1);
    EXPECT_EQ(count_log("hidden_at_first"), 1);  // the fixture logs at debug level
}
TEST_F(WorkerTest, EveryLogLineIsOneJsonObjectWithTimeLevelAndEvent) {
    transport->fail_next_reads({timeout_error()});
    (void)worker->step();
    (void)worker->step();
    for (const Json& line : log_lines()) {
        EXPECT_TRUE(line.contains("ts"));
        EXPECT_TRUE(line.contains("level"));
        EXPECT_TRUE(line.contains("event"));
    }
    EXPECT_FALSE(log_lines().empty());
}
// ------------------------------------------------------------------ gateway threads
TEST(GatewayTest, RunsMachinesAndDeliversThemOverTheSinkThenStopsPromptly) {
    ScratchDirectory scratch;
    SystemClock clock;
    SequentialIds ids;
    std::ostringstream log_output;
    Logger logger(log_output, clock, LogLevel::kDebug);
    auto storage = Storage::open(scratch.file("gateway.db"), default_options(), clock, ids);
    ASSERT_TRUE(storage.ok());
    auto database = std::move(storage).take_value();
    FakeSink sink;
    GatewayTiming timing;
    timing.status_interval = 50ms;
    timing.dispatcher.backoff_base = 100ms;
    Gateway gateway("gateway-01", *database, &sink, clock, logger, timing);
    auto config =
        load_machine_config_file(repo_path("config/machines/machine-01.json")).config.value();
    config.connection.poll_interval = 100ms;
    auto transport = std::make_unique<FakeTransport>();
    for (std::uint16_t i = 0; i < 6; ++i) {
        transport->set_register(ReadFunction::kHoldingRegisters, i, i == 3 ? 1450 : 100);
    }
    gateway.add_machine(std::make_unique<MachineWorker>(config, std::move(transport), *database,
                                                        ids, clock, logger));
    gateway.start();
    std::this_thread::sleep_for(700ms);
    const auto stop_started = std::chrono::steady_clock::now();
    gateway.stop();
    EXPECT_LT(std::chrono::steady_clock::now() - stop_started, 1s);  // no waiting for intervals
    gateway.stop();                                                  // safe twice
    const auto received = sink.received();
    int telemetry = 0;
    int retained_status = 0;
    for (const auto& delivered : received) {
        telemetry += delivered.topic == "machinaedge/machine-01/telemetry" ? 1 : 0;
        if (delivered.topic == "machinaedge/gateway-01/status") {
            EXPECT_TRUE(delivered.retain);
            ++retained_status;
        }
    }
    EXPECT_GE(telemetry, 3);
    EXPECT_GE(retained_status, 2);
    EXPECT_EQ(database->status().telemetry_rows >= 3U, true);
}
// A retained status that was built while the broker was unreachable must never be published, and
// a reconnection must be announced at once.
TEST(GatewayTest, StatusIsPublishedOnlyWhileConnectedAndAtOnceAfterAReconnect) {
    ScratchDirectory scratch;
    SystemClock clock;
    SequentialIds ids;
    std::ostringstream log_output;
    Logger logger(log_output, clock);
    auto database =
        Storage::open(scratch.file("gateway.db"), default_options(), clock, ids).take_value();
    FakeSink sink;
    sink.set_mode(FakeSink::Mode::kDown);
    GatewayTiming timing;
    timing.status_interval = 60s;  // far longer than the test: only a reconnect can trigger it
    timing.dispatcher.backoff_base = 100ms;
    Gateway gateway("gateway-01", *database, &sink, clock, logger, timing);
    auto config =
        load_machine_config_file(repo_path("config/machines/machine-01.json")).config.value();
    config.connection.poll_interval = 100ms;
    gateway.add_machine(std::make_unique<MachineWorker>(config, std::make_unique<FakeTransport>(),
                                                        *database, ids, clock, logger));
    gateway.start();
    std::this_thread::sleep_for(500ms);
    const auto status_count = [&sink] {
        int count = 0;
        for (const auto& delivered : sink.received()) {
            count += delivered.topic == "machinaedge/gateway-01/status" ? 1 : 0;
        }
        return count;
    };
    EXPECT_EQ(status_count(), 0);  // broker down: nothing published, nothing stale left behind
    sink.set_mode(FakeSink::Mode::kUp);
    std::this_thread::sleep_for(700ms);
    gateway.stop();
    ASSERT_GE(status_count(), 1);
    Json first;
    for (const auto& delivered : sink.received()) {
        if (delivered.topic == "machinaedge/gateway-01/status") {
            first = Json::parse(delivered.payload);
            break;
        }
    }
    EXPECT_EQ(first.at("mqtt").at("state"), "connected");
    // outbox_pending is not asserted here: the dispatcher may already have drained the backlog by
    // the time the status is built. The field itself is covered by the StatusMessage tests.
}
// Retention: sent rows younger than 24 hours must survive pruning. The prune runs often here, so
// a wrong cutoff (for example one in the future) would delete them within the test.
TEST(GatewayTest, PruningKeepsRecentlyAcknowledgedRows) {
    ScratchDirectory scratch;
    SystemClock clock;
    SequentialIds ids;
    std::ostringstream log_output;
    Logger logger(log_output, clock);
    auto database =
        Storage::open(scratch.file("gateway.db"), default_options(), clock, ids).take_value();
    FakeSink sink;
    GatewayTiming timing;
    timing.prune_interval = 50ms;
    timing.dispatcher.backoff_base = 50ms;
    Gateway gateway("gateway-01", *database, &sink, clock, logger, timing);
    auto config =
        load_machine_config_file(repo_path("config/machines/machine-01.json")).config.value();
    config.connection.poll_interval = 100ms;
    gateway.add_machine(std::make_unique<MachineWorker>(config, std::make_unique<FakeTransport>(),
                                                        *database, ids, clock, logger));
    gateway.start();
    std::this_thread::sleep_for(800ms);
    gateway.stop();
    const RawDatabase raw(scratch.file("gateway.db"));
    EXPECT_GE(raw.integer("SELECT COUNT(*) FROM outbox WHERE sent_utc IS NOT NULL"), 3);
}
// The first status is built before the first poll finished and says "disconnected". A change of a
// link state must be announced at once, not after the status interval.
class SlowFirstConnect final : public FakeTransport {
  public:
    [[nodiscard]] std::optional<ModbusError> connect() override {
        std::this_thread::sleep_for(300ms);
        return FakeTransport::connect();
    }
};
TEST(GatewayTest, AChangeOfLinkStateIsPublishedAtOnceNotAfterTheInterval) {
    ScratchDirectory scratch;
    SystemClock clock;
    SequentialIds ids;
    std::ostringstream log_output;
    Logger logger(log_output, clock);
    auto database =
        Storage::open(scratch.file("gateway.db"), default_options(), clock, ids).take_value();
    FakeSink sink;
    GatewayTiming timing;
    timing.status_interval = 60s;  // only a change can explain a second status
    Gateway gateway("gateway-01", *database, &sink, clock, logger, timing);
    auto config =
        load_machine_config_file(repo_path("config/machines/machine-01.json")).config.value();
    config.connection.poll_interval = 100ms;
    gateway.add_machine(std::make_unique<MachineWorker>(
        config, std::make_unique<SlowFirstConnect>(), *database, ids, clock, logger));
    gateway.start();
    std::this_thread::sleep_for(1200ms);
    gateway.stop();
    std::vector<std::string> link_states;
    for (const auto& delivered : sink.received()) {
        if (delivered.topic == "machinaedge/gateway-01/status") {
            link_states.push_back(Json::parse(delivered.payload)
                                      .at("machine_links")
                                      .at(0)
                                      .at("state")
                                      .get<std::string>());
        }
    }
    ASSERT_GE(link_states.size(), 2U);
    EXPECT_EQ(link_states.front(), "disconnected");  // before the first poll finished
    EXPECT_EQ(link_states.back(), "connected");      // announced without waiting 60 s
}
TEST(GatewayTest, WithoutASinkTheGatewayStillPollsAndStores) {
    ScratchDirectory scratch;
    SystemClock clock;
    SequentialIds ids;
    std::ostringstream log_output;
    Logger logger(log_output, clock);
    auto database =
        Storage::open(scratch.file("gateway.db"), default_options(), clock, ids).take_value();
    Gateway gateway("gateway-01", *database, nullptr, clock, logger);
    auto config =
        load_machine_config_file(repo_path("config/machines/machine-01.json")).config.value();
    config.connection.poll_interval = 100ms;
    gateway.add_machine(std::make_unique<MachineWorker>(config, std::make_unique<FakeTransport>(),
                                                        *database, ids, clock, logger));
    gateway.start();
    std::this_thread::sleep_for(450ms);
    gateway.stop();
    EXPECT_GE(database->status().telemetry_rows, 3U);
    EXPECT_GE(database->status().pending_outbox, 3U);  // waiting for a broker that is not there
}
}  // namespace
