#include "machinaedge/storage.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "storage_test_support.hpp"
#include "test_support.hpp"

namespace {

using machinaedge::StorageErrorKind;
using machinaedge::StorageState;
using machinaedge::testing::default_options;
using machinaedge::testing::make_anomaly;
using machinaedge::testing::make_sample;
using machinaedge::testing::ManualClock;
using machinaedge::testing::RawDatabase;
using machinaedge::testing::ScratchDirectory;
using machinaedge::testing::SequentialIds;
using machinaedge::testing::uuid_with_suffix;
using Json = nlohmann::json;
using namespace std::chrono_literals;

class StorageTest : public ::testing::Test {
  protected:
    std::unique_ptr<machinaedge::Storage>
    open(machinaedge::StorageOptions options = default_options()) {
        auto result =
            machinaedge::Storage::open(scratch.file("gateway.db"), std::move(options), clock, ids);
        EXPECT_TRUE(result.ok()) << (result.ok() ? "" : result.error().message);
        return result.ok() ? std::move(result).take_value() : nullptr;
    }

    [[nodiscard]] RawDatabase raw() const {
        return RawDatabase(scratch.file("gateway.db"));
    }

    ScratchDirectory scratch;
    ManualClock clock;
    SequentialIds ids;
};

// ---------------------------------------------------------------- opening and schema

TEST_F(StorageTest, CreatesTheSchemaAndEnablesWal) {
    ASSERT_NE(open(), nullptr);
    const RawDatabase database = raw();
    EXPECT_EQ(database.text("PRAGMA journal_mode"), "wal");
    for (const char* table : {"telemetry", "anomalies", "outbox", "schema_migrations"}) {
        EXPECT_EQ(
            database.integer(
                std::string("SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='") +
                table + "'"),
            1)
            << table;
    }
    EXPECT_EQ(database.integer("SELECT MAX(version) FROM schema_migrations"),
              machinaedge::latest_schema_version());
}

TEST_F(StorageTest, ReopeningDoesNotReapplyMigrations) {
    {
        ASSERT_NE(open(), nullptr);
    }
    {
        ASSERT_NE(open(), nullptr);
    }
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM schema_migrations"), 1);
}

TEST_F(StorageTest, RefusesADatabaseNewerThanThisGateway) {
    {
        ASSERT_NE(open(), nullptr);
    }
    const RawDatabase writer(scratch.file("gateway.db"), true);
    ASSERT_EQ(writer.exec("INSERT INTO schema_migrations (version, name, applied_utc) VALUES (99, "
                          "'future', 'x')"),
              SQLITE_OK);
    auto result =
        machinaedge::Storage::open(scratch.file("gateway.db"), default_options(), clock, ids);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().kind, StorageErrorKind::kSchema);
    EXPECT_NE(result.error().message.find("newer"), std::string::npos);
}

TEST_F(StorageTest, RejectsInvalidOptionsBeforeTouchingTheDisk) {
    machinaedge::StorageOptions options = default_options();
    options.gateway_id = "Gateway 01";
    EXPECT_EQ(machinaedge::Storage::open(scratch.file("a.db"), options, clock, ids).error().kind,
              StorageErrorKind::kInvalidArgument);
    options = default_options();
    for (const char* bad :
         {"", "/leading", "trailing/", "has space", "wild#card", "plus+sign", "UPPER"}) {
        options.topic_prefix = bad;
        EXPECT_EQ(
            machinaedge::Storage::open(scratch.file("b.db"), options, clock, ids).error().kind,
            StorageErrorKind::kInvalidArgument)
            << bad;
    }
    EXPECT_FALSE(std::filesystem::exists(scratch.file("a.db")));
    EXPECT_FALSE(std::filesystem::exists(scratch.file("b.db")));
}

TEST_F(StorageTest, ReportsAnUnopenablePath) {
    const auto result = machinaedge::Storage::open(scratch.file("missing-dir/gateway.db"),
                                                   default_options(), clock, ids);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().kind, StorageErrorKind::kOpen);
}

TEST_F(StorageTest, ReportsAFileThatIsNotADatabase) {
    scratch.write("gateway.db", std::string(4096, 'x'));
    const auto result =
        machinaedge::Storage::open(scratch.file("gateway.db"), default_options(), clock, ids);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().kind, StorageErrorKind::kCorrupt);
}

// ---------------------------------------------------------------- migrations

TEST(Migrations, ARollbackLeavesNoPartialSchema) {
    const ScratchDirectory scratch;
    const RawDatabase database(scratch.file("m.db"), true);
    // RawDatabase opens read-only unless writable; create the file first.
    sqlite3* handle = nullptr;
    ASSERT_EQ(sqlite3_open(scratch.file("m.db").string().c_str(), &handle), SQLITE_OK);
    const machinaedge::Migration good{1, "good", "CREATE TABLE one (a INTEGER) STRICT;"};
    const machinaedge::Migration bad{
        2, "bad", "CREATE TABLE two (a INTEGER) STRICT; CREATE TABLE one (a INTEGER);"};
    const machinaedge::Migration list[] = {good, bad};
    const auto error = machinaedge::apply_migrations(handle, list, "2026-12-04T10:00:00.000Z");
    ASSERT_TRUE(error.has_value());
    EXPECT_EQ(error->kind, StorageErrorKind::kSchema);
    EXPECT_NE(error->message.find("rolled back"), std::string::npos);
    EXPECT_EQ(machinaedge::current_schema_version(handle).value(),
              1);  // migration 1 stayed, 2 left nothing
    sqlite3_stmt* statement = nullptr;
    sqlite3_prepare_v2(handle, "SELECT COUNT(*) FROM sqlite_master WHERE name = 'two'", -1,
                       &statement, nullptr);
    sqlite3_step(statement);
    EXPECT_EQ(sqlite3_column_int(statement, 0), 0);  // the half-applied table was rolled back
    sqlite3_finalize(statement);
    sqlite3_close(handle);
}

TEST(Migrations, VersionsMustBeContiguousFromOne) {
    sqlite3* handle = nullptr;
    ASSERT_EQ(sqlite3_open(":memory:", &handle), SQLITE_OK);
    const machinaedge::Migration gap[] = {{1, "a", "SELECT 1;"}, {3, "c", "SELECT 1;"}};
    EXPECT_TRUE(machinaedge::apply_migrations(handle, gap, "t").has_value());
    const machinaedge::Migration from_two[] = {{2, "b", "SELECT 1;"}};
    EXPECT_TRUE(machinaedge::apply_migrations(handle, from_two, "t").has_value());
    sqlite3_close(handle);
}

TEST(Migrations, ANewMigrationIsAppliedOnTopOfAnExistingDatabase) {
    sqlite3* handle = nullptr;
    ASSERT_EQ(sqlite3_open(":memory:", &handle), SQLITE_OK);
    const machinaedge::Migration first[] = {{1, "a", "CREATE TABLE a (x INTEGER) STRICT;"}};
    ASSERT_FALSE(machinaedge::apply_migrations(handle, first, "t").has_value());
    const machinaedge::Migration both[] = {first[0],
                                           {2, "b", "CREATE TABLE b (y INTEGER) STRICT;"}};
    ASSERT_FALSE(machinaedge::apply_migrations(handle, both, "t").has_value());
    EXPECT_EQ(machinaedge::current_schema_version(handle).value(), 2);
    sqlite3_close(handle);
}

TEST(Migrations, ClassifiesSqliteCodes) {
    EXPECT_EQ(machinaedge::classify_sqlite_code(SQLITE_BUSY), StorageErrorKind::kBusy);
    EXPECT_EQ(machinaedge::classify_sqlite_code(SQLITE_BUSY_SNAPSHOT), StorageErrorKind::kBusy);
    EXPECT_EQ(machinaedge::classify_sqlite_code(SQLITE_LOCKED), StorageErrorKind::kBusy);
    EXPECT_EQ(machinaedge::classify_sqlite_code(SQLITE_FULL), StorageErrorKind::kFull);
    EXPECT_EQ(machinaedge::classify_sqlite_code(SQLITE_CONSTRAINT_UNIQUE),
              StorageErrorKind::kConstraint);
    EXPECT_EQ(machinaedge::classify_sqlite_code(SQLITE_CONSTRAINT_DATATYPE),
              StorageErrorKind::kConstraint);
    EXPECT_EQ(machinaedge::classify_sqlite_code(SQLITE_CORRUPT), StorageErrorKind::kCorrupt);
    EXPECT_EQ(machinaedge::classify_sqlite_code(SQLITE_NOTADB), StorageErrorKind::kCorrupt);
    EXPECT_EQ(machinaedge::classify_sqlite_code(SQLITE_CANTOPEN), StorageErrorKind::kOpen);
    EXPECT_EQ(machinaedge::classify_sqlite_code(SQLITE_IOERR_WRITE), StorageErrorKind::kIo);
    EXPECT_EQ(machinaedge::classify_sqlite_code(SQLITE_READONLY), StorageErrorKind::kIo);
}

// ---------------------------------------------------------------- commit

TEST_F(StorageTest, CommitWritesTelemetryAnomaliesAndOutboxRowsTogether) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    const std::vector<machinaedge::AnomalyEvent> anomalies{make_anomaly(uuid_with_suffix(1)),
                                                           make_anomaly(uuid_with_suffix(2))};
    const auto result = storage->commit(make_sample(), anomalies);
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_EQ(result.value().sequence, 0U);

    const RawDatabase database = raw();
    EXPECT_EQ(database.integer("SELECT COUNT(*) FROM telemetry"), 1);
    EXPECT_EQ(database.integer("SELECT COUNT(*) FROM anomalies"), 2);
    EXPECT_EQ(database.integer("SELECT COUNT(*) FROM outbox"), 3);  // one telemetry + two anomalies
    EXPECT_EQ(database.text("SELECT message_id FROM telemetry"), result.value().message_id);
    EXPECT_EQ(database.text("SELECT ts_utc FROM telemetry"), "2026-12-04T10:00:00.000Z");
}

TEST_F(StorageTest, PayloadsAreContractDocumentsAndTopicsFollowTheConvention) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    const std::vector<machinaedge::AnomalyEvent> anomalies{make_anomaly(uuid_with_suffix(1))};
    const auto committed = storage->commit(make_sample(), anomalies);
    ASSERT_TRUE(committed.ok());
    const auto pending = storage->pending_outbox(10);
    ASSERT_TRUE(pending.ok());
    ASSERT_EQ(pending.value().size(), 2U);

    const auto& telemetry = pending.value().at(0);
    EXPECT_EQ(telemetry.topic, "machinaedge/machine-01/telemetry");
    const Json telemetry_payload = Json::parse(telemetry.payload_json);
    EXPECT_EQ(telemetry_payload.at("sequence"), 0);
    EXPECT_EQ(telemetry_payload.at("gateway_id"), "gateway-01");
    EXPECT_EQ(telemetry.message_id, telemetry_payload.at("message_id").get<std::string>());

    const auto& anomaly = pending.value().at(1);
    EXPECT_EQ(anomaly.topic, "machinaedge/machine-01/anomaly");
    EXPECT_EQ(Json::parse(anomaly.payload_json).at("event_id"), uuid_with_suffix(1));
    EXPECT_EQ(anomaly.message_id, uuid_with_suffix(1));

    // The stored payload is byte-identical to what will be published.
    EXPECT_EQ(raw().text("SELECT payload_json FROM telemetry"), telemetry.payload_json);
}

TEST_F(StorageTest, TopicPrefixIsConfigurable) {
    machinaedge::StorageOptions options = default_options();
    options.topic_prefix = "plant/line-1";
    auto storage = open(options);
    ASSERT_NE(storage, nullptr);
    ASSERT_TRUE(storage->commit(make_sample(), {}).ok());
    EXPECT_EQ(storage->pending_outbox(1).value().at(0).topic, "plant/line-1/machine-01/telemetry");
}

TEST_F(StorageTest, AFailingAnomalyRollsBackTheWholeCommit) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    // The second anomaly repeats an event id: the UNIQUE constraint fails after telemetry and one
    // anomaly were inserted.
    const std::vector<machinaedge::AnomalyEvent> anomalies{make_anomaly(uuid_with_suffix(1)),
                                                           make_anomaly(uuid_with_suffix(1))};
    const auto result = storage->commit(make_sample(), anomalies);
    ASSERT_FALSE(result.ok());
    EXPECT_EQ(result.error().kind, StorageErrorKind::kConstraint);

    const RawDatabase database = raw();
    EXPECT_EQ(database.integer("SELECT COUNT(*) FROM telemetry"), 0);
    EXPECT_EQ(database.integer("SELECT COUNT(*) FROM anomalies"), 0);
    EXPECT_EQ(database.integer("SELECT COUNT(*) FROM outbox"), 0);
}

TEST_F(StorageTest, StorageStaysUsableAfterAFailedCommit) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    const std::vector<machinaedge::AnomalyEvent> duplicate{make_anomaly(uuid_with_suffix(1)),
                                                           make_anomaly(uuid_with_suffix(1))};
    ASSERT_FALSE(storage->commit(make_sample(), duplicate).ok());
    const auto next = storage->commit(make_sample(), {});
    ASSERT_TRUE(next.ok()) << next.error().message;
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM telemetry"), 1);
}

TEST_F(StorageTest, InvalidDataIsRejectedWithoutWritingAnything) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    machinaedge::Sample incomplete = make_sample();
    incomplete.readings.erase(machinaedge::Metric::kPressure);
    EXPECT_EQ(storage->commit(incomplete, {}).error().kind, StorageErrorKind::kInvalidArgument);

    const std::vector<machinaedge::AnomalyEvent> wrong_machine{
        make_anomaly(uuid_with_suffix(1), "machine-99")};
    EXPECT_EQ(storage->commit(make_sample(), wrong_machine).error().kind,
              StorageErrorKind::kInvalidArgument);

    machinaedge::AnomalyEvent no_threshold = make_anomaly(uuid_with_suffix(2));
    no_threshold.threshold.reset();
    const std::vector<machinaedge::AnomalyEvent> events{no_threshold};
    EXPECT_EQ(storage->commit(make_sample(), events).error().kind,
              StorageErrorKind::kInvalidArgument);

    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM telemetry"), 0);
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM outbox"), 0);
}

// The Python test (tests/integration/test_cpp_contract_output.py) opens this file the way the
// backend will (read-only) and validates every stored payload against the JSON Schemas.
TEST_F(StorageTest, WritesAPopulatedDatabaseForSchemaValidation) {
#ifdef MACHINAEDGE_CONTRACT_OUTPUT_DIR
    const std::filesystem::path directory(MACHINAEDGE_CONTRACT_OUTPUT_DIR);
    std::filesystem::create_directories(directory);
    const std::filesystem::path target = directory / "gateway.db";
    for (const char* suffix : {"", "-wal", "-shm"}) {
        std::filesystem::remove(std::filesystem::path(target.string() + suffix));
    }
    {
        auto storage = machinaedge::Storage::open(target, default_options(), clock, ids);
        ASSERT_TRUE(storage.ok()) << storage.error().message;
        auto& db = *storage.value();
        for (int i = 0; i < 20; ++i) {
            machinaedge::Sample sample =
                make_sample("machine-01", 65.0 + i, std::chrono::seconds(i));
            sample.readings[machinaedge::Metric::kCurrent] = {8.4, machinaedge::Quality::kGood};
            sample.readings[machinaedge::Metric::kVoltage] = {230.0, machinaedge::Quality::kGood};
            if (i == 7) {
                sample.readings[machinaedge::Metric::kTemperature] = {
                    131.7, machinaedge::Quality::kSuspect};
            }
            std::vector<machinaedge::AnomalyEvent> anomalies;
            if (i == 10) {
                machinaedge::AnomalyEvent event = make_anomaly(uuid_with_suffix(500), "machine-01");
                event.diagnosis = machinaedge::Diagnosis{"bearing_wear",
                                                         "Motor bearing wear suspected",
                                                         "Inspect motor bearings and lubrication",
                                                         {"vibration high"}};
                anomalies.push_back(event);
            }
            ASSERT_TRUE(db.commit(sample, anomalies).ok());
        }
        ASSERT_TRUE(db.commit(make_sample("legacy-press-02", 58.0), {}).ok());
        const auto pending = db.pending_outbox(5);
        ASSERT_TRUE(pending.ok());
        for (const auto& record : pending.value()) {
            ASSERT_FALSE(db.mark_sent(record.id).has_value());  // a mix of sent and unsent rows
        }
    }  // closing checkpoints the WAL, so the file is self-contained
#else
    GTEST_SKIP() << "MACHINAEDGE_CONTRACT_OUTPUT_DIR is not defined";
#endif
}

TEST_F(StorageTest, ReadersSeeCommittedDataWhileTheWriterIsOpen) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    ASSERT_TRUE(storage->commit(make_sample(), {}).ok());
    const RawDatabase reader = raw();  // a second, read-only connection, as the backend will use
    EXPECT_EQ(reader.integer("SELECT COUNT(*) FROM telemetry"), 1);
    ASSERT_TRUE(storage->commit(make_sample("machine-01", 66.0, 1000ms), {}).ok());
    EXPECT_EQ(reader.integer("SELECT COUNT(*) FROM telemetry"),
              2);  // sees new data without reopening
    EXPECT_EQ(reader.exec("DELETE FROM telemetry"), SQLITE_READONLY);  // and cannot change anything
}

}  // namespace
