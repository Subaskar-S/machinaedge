#include "machinaedge/storage.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <thread>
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
using namespace std::chrono_literals;

class StorageBehaviour : public ::testing::Test {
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

// ---------------------------------------------------------------- sequence numbers

TEST_F(StorageBehaviour, SequencesStartAtZeroPerMachineAndCountUp) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    EXPECT_EQ(storage->commit(make_sample("machine-01"), {}).value().sequence, 0U);
    EXPECT_EQ(storage->commit(make_sample("machine-01"), {}).value().sequence, 1U);
    EXPECT_EQ(storage->commit(make_sample("legacy-press-02"), {}).value().sequence,
              0U);  // independent counter
    EXPECT_EQ(storage->commit(make_sample("machine-01"), {}).value().sequence, 2U);
    EXPECT_EQ(storage->next_sequence("machine-01"), 3U);
    EXPECT_EQ(storage->next_sequence("never-seen"), 0U);
}

// Requirement 4.4
TEST_F(StorageBehaviour, SequencesContinueAfterARestart) {
    {
        auto storage = open();
        ASSERT_NE(storage, nullptr);
        for (int i = 0; i < 5; ++i) {
            ASSERT_TRUE(storage->commit(make_sample("machine-01"), {}).ok());
        }
        ASSERT_TRUE(storage->commit(make_sample("legacy-press-02"), {}).ok());
    }
    auto reopened = open();
    ASSERT_NE(reopened, nullptr);
    EXPECT_EQ(reopened->next_sequence("machine-01"), 5U);
    EXPECT_EQ(reopened->next_sequence("legacy-press-02"), 1U);
    EXPECT_EQ(reopened->commit(make_sample("machine-01"), {}).value().sequence, 5U);
}

TEST_F(StorageBehaviour, ADifferentGatewayIdHasItsOwnSequenceSpace) {
    {
        auto storage = open();
        ASSERT_TRUE(storage->commit(make_sample(), {}).ok());
        ASSERT_TRUE(storage->commit(make_sample(), {}).ok());
    }
    machinaedge::StorageOptions other = default_options();
    other.gateway_id = "gateway-02";
    auto storage = open(other);
    ASSERT_NE(storage, nullptr);
    EXPECT_EQ(storage->commit(make_sample(), {}).value().sequence, 0U);
}

TEST_F(StorageBehaviour, ALostSampleLeavesAGapInTheSequence) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    ASSERT_EQ(storage->commit(make_sample(), {}).value().sequence, 0U);
    const std::vector<machinaedge::AnomalyEvent> duplicate{make_anomaly(uuid_with_suffix(1)),
                                                           make_anomaly(uuid_with_suffix(1))};
    ASSERT_FALSE(
        storage->commit(make_sample(), duplicate).ok());  // sequence 1 is consumed and lost
    ASSERT_EQ(storage->commit(make_sample(), {}).value().sequence, 2U);
    EXPECT_EQ(raw().integer("SELECT GROUP_CONCAT(sequence) = '0,2' FROM (SELECT sequence FROM "
                            "telemetry ORDER BY sequence)"),
              1);
    EXPECT_EQ(storage->status().dropped_samples, 1U);
}

// Property P7: across any interleaving of commits (some failing) and restarts, every sequence
// number handed out for a machine is strictly greater than every one stored before it.
TEST_F(StorageBehaviour, P7_SequenceNumbersStayStrictlyIncreasingAcrossRestartsAndFailures) {
    std::mt19937 engine(7);  // fixed seed: deterministic
    const auto draw = [&engine](std::uint32_t upper_inclusive) {
        return std::uniform_int_distribution<std::uint32_t>(0, upper_inclusive)(engine);
    };
    const std::vector<std::string> machines{"machine-01", "legacy-press-02", "machine-03"};
    std::map<std::string, std::int64_t> highest_returned;  // per machine, -1 = none yet
    for (const auto& machine : machines) {
        highest_returned[machine] = -1;
    }
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    unsigned next_event = 100;
    for (int step = 0; step < 600; ++step) {
        const std::uint32_t action = draw(9);
        if (action == 0) {
            storage.reset();  // restart
            storage = open();
            ASSERT_NE(storage, nullptr);
            continue;
        }
        const std::string& machine = machines.at(draw(2));
        std::vector<machinaedge::AnomalyEvent> anomalies;
        if (action == 1) {  // a commit that fails after partial work
            anomalies = {make_anomaly(uuid_with_suffix(++next_event), machine),
                         make_anomaly(uuid_with_suffix(next_event), machine)};
        }
        const auto before = storage->next_sequence(machine);
        const auto result = storage->commit(make_sample(machine), anomalies);
        if (result.ok()) {
            ASSERT_GT(static_cast<std::int64_t>(result.value().sequence),
                      highest_returned.at(machine))
                << "step " << step << " " << machine;
            ASSERT_EQ(result.value().sequence, before);
            highest_returned[machine] = static_cast<std::int64_t>(result.value().sequence);
        } else {
            ASSERT_GT(storage->next_sequence(machine), before);  // the number was consumed
        }
        // Whatever happened, the next number must exceed everything stored for this machine.
        const std::int64_t stored_max =
            raw().integer("SELECT COALESCE(MAX(sequence), -1) FROM telemetry WHERE machine_id = '" +
                          machine + "'");
        ASSERT_GT(static_cast<std::int64_t>(storage->next_sequence(machine)), stored_max)
            << "step " << step;
    }
    // No duplicates were ever stored.
    EXPECT_EQ(raw().integer(
                  "SELECT COUNT(*) - COUNT(DISTINCT machine_id || ':' || sequence) FROM telemetry"),
              0);
}

// ---------------------------------------------------------------- events without a sample
TEST_F(StorageBehaviour, CommitEventsStoresAnomaliesAndOutboxRowsWithoutATelemetryRow) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    machinaedge::AnomalyEvent event = make_anomaly(uuid_with_suffix(1));
    event.kind = machinaedge::AnomalyKind::kCommunicationLoss;
    event.metric.reset();
    event.value.reset();
    event.threshold.reset();
    event.message = "Communication lost";
    ASSERT_FALSE(storage->commit_events(std::vector{event}).has_value());
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM anomalies"), 1);
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM telemetry"), 0);
    const auto pending = storage->pending_outbox(10);
    ASSERT_TRUE(pending.ok());
    ASSERT_EQ(pending.value().size(), 1U);
    EXPECT_EQ(pending.value().front().topic, "machinaedge/machine-01/anomaly");
    EXPECT_EQ(pending.value().front().message_id, event.event_id);
}
TEST_F(StorageBehaviour, CommitEventsIsAllOrNothingAndDoesNotCountADroppedSample) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    const std::vector events{make_anomaly(uuid_with_suffix(1)), make_anomaly(uuid_with_suffix(1))};
    EXPECT_TRUE(storage->commit_events(events).has_value());  // duplicate event id
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM anomalies"), 0);
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM outbox"), 0);
    EXPECT_EQ(storage->status().dropped_samples, 0U);
}
TEST_F(StorageBehaviour, CommitEventsWithNothingToStoreIsANoOp) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    EXPECT_FALSE(storage->commit_events({}).has_value());
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM outbox"), 0);
}
TEST_F(StorageBehaviour, CommitEventsRejectsAnEventThatBreaksTheContract) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    machinaedge::AnomalyEvent bad = make_anomaly(uuid_with_suffix(1));
    bad.message.clear();
    const auto error = storage->commit_events(std::vector{bad});
    ASSERT_TRUE(error.has_value());
    EXPECT_EQ(error->kind, machinaedge::StorageErrorKind::kInvalidArgument);
    EXPECT_EQ(storage->status().state, machinaedge::StorageState::kOk);  // a caller error
}
// ---------------------------------------------------------------- outbox

TEST_F(StorageBehaviour, OutboxIsReturnedOldestFirstAndHonoursTheLimit) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    for (int i = 0; i < 5; ++i) {
        ASSERT_TRUE(storage->commit(make_sample("machine-01", 60.0 + i), {}).ok());
    }
    const auto first = storage->pending_outbox(3);
    ASSERT_TRUE(first.ok());
    ASSERT_EQ(first.value().size(), 3U);
    for (std::size_t i = 1; i < first.value().size(); ++i) {
        EXPECT_LT(first.value().at(i - 1).id, first.value().at(i).id);
    }
    EXPECT_EQ(storage->pending_outbox(100).value().size(), 5U);
    EXPECT_TRUE(storage->pending_outbox(0).value().empty());
}

TEST_F(StorageBehaviour, MarkSentRemovesRowsFromThePendingListAndIsIdempotent) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    ASSERT_TRUE(storage->commit(make_sample(), {}).ok());
    ASSERT_TRUE(storage->commit(make_sample(), {}).ok());
    const auto pending = storage->pending_outbox(10).value();
    ASSERT_EQ(pending.size(), 2U);
    EXPECT_FALSE(storage->mark_sent(pending.at(0).id).has_value());
    EXPECT_FALSE(
        storage->mark_sent(pending.at(0).id).has_value());    // second time: no error, no change
    EXPECT_FALSE(storage->mark_sent(987654321).has_value());  // unknown id: no error
    const auto remaining = storage->pending_outbox(10).value();
    ASSERT_EQ(remaining.size(), 1U);
    EXPECT_EQ(remaining.at(0).id, pending.at(1).id);
    EXPECT_EQ(storage->status().pending_outbox, 1U);
}

TEST_F(StorageBehaviour, MarkingARowSentTwiceKeepsTheFirstAcknowledgementTime) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    ASSERT_TRUE(storage->commit(make_sample(), {}).ok());
    const auto id = storage->pending_outbox(1).value().at(0).id;
    ASSERT_FALSE(storage->mark_sent(id).has_value());  // acknowledged at 10:00:00
    const std::string first =
        raw().text("SELECT sent_utc FROM outbox WHERE id = " + std::to_string(id));
    EXPECT_EQ(first, "2026-12-04T10:00:00.000Z");
    clock.advance(5h);
    ASSERT_FALSE(storage->mark_sent(id).has_value());  // a duplicate acknowledgement arrives later
    EXPECT_EQ(raw().text("SELECT sent_utc FROM outbox WHERE id = " + std::to_string(id)), first);
}

TEST_F(StorageBehaviour, UnsentRowsSurviveARestart) {
    {
        auto storage = open();
        ASSERT_TRUE(storage->commit(make_sample(), {}).ok());
        ASSERT_TRUE(storage->commit(make_sample(), {}).ok());
        const auto pending = storage->pending_outbox(10).value();
        ASSERT_FALSE(storage->mark_sent(pending.at(0).id).has_value());
    }
    auto reopened = open();
    ASSERT_NE(reopened, nullptr);
    EXPECT_EQ(reopened->pending_outbox(10).value().size(), 1U);
}

TEST_F(StorageBehaviour, OnlySentRowsOlderThanTheCutoffArePruned) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(storage->commit(make_sample(), {}).ok());
    }
    const auto rows = storage->pending_outbox(10).value();
    ASSERT_FALSE(storage->mark_sent(rows.at(0).id).has_value());  // sent at 10:00:00
    clock.advance(2h);
    ASSERT_FALSE(storage->mark_sent(rows.at(1).id).has_value());  // sent at 12:00:00
    // row 2 stays unsent

    const auto pruned = storage->prune_sent_outbox(clock.now() - 1h);  // cutoff 11:00:00
    ASSERT_TRUE(pruned.ok());
    EXPECT_EQ(pruned.value(), 1U);  // only the one sent before the cutoff
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM outbox"), 2);
    EXPECT_EQ(storage->pending_outbox(10).value().size(), 1U);  // the unsent row is never pruned
    EXPECT_EQ(storage->prune_sent_outbox(clock.now() + 24h).value(),
              1U);  // now the second sent row goes
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM outbox"), 1);
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM telemetry"),
              3);  // telemetry history is untouched
}

// ---------------------------------------------------------------- health (requirement 4.5)

TEST_F(StorageBehaviour, StatusReflectsRowsAndStartsHealthy) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    EXPECT_EQ(storage->status().state, StorageState::kOk);
    ASSERT_TRUE(storage->commit(make_sample(), {}).ok());
    const auto status = storage->status();
    EXPECT_EQ(status.telemetry_rows, 1U);
    EXPECT_EQ(status.pending_outbox, 1U);
    EXPECT_EQ(status.dropped_samples, 0U);
    EXPECT_FALSE(status.last_error.has_value());
}

TEST_F(StorageBehaviour, ALockedDatabaseIsDegradedAndRecoversWhenTheLockIsReleased) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    ASSERT_TRUE(storage->commit(make_sample(), {}).ok());
    {
        const RawDatabase blocker(scratch.file("gateway.db"), true);
        ASSERT_EQ(blocker.exec("BEGIN IMMEDIATE"), SQLITE_OK);  // another writer holds the lock
        const auto started = std::chrono::steady_clock::now();
        const auto result = storage->commit(make_sample(), {});
        const auto waited = std::chrono::steady_clock::now() - started;
        ASSERT_FALSE(result.ok());
        EXPECT_EQ(result.error().kind, StorageErrorKind::kBusy);
        EXPECT_GE(waited, 80ms);  // it waited for the configured busy timeout (100 ms) ...
        EXPECT_LT(waited, 2s);    // ... and not indefinitely
        EXPECT_EQ(storage->status().state, StorageState::kDegraded);
        EXPECT_EQ(storage->status().dropped_samples, 1U);
        ASSERT_EQ(blocker.exec("ROLLBACK"), SQLITE_OK);
    }
    ASSERT_TRUE(storage->commit(make_sample(), {}).ok());
    EXPECT_EQ(storage->status().state, StorageState::kOk);
    EXPECT_FALSE(storage->status().last_error.has_value());
    EXPECT_EQ(storage->status().telemetry_rows, 2U);
}

TEST_F(StorageBehaviour, ADatabaseThatReachedItsSizeLimitIsFailedAndKeepsOldData) {
    machinaedge::StorageOptions options = default_options();
    options.max_database_bytes = std::uint64_t{64} * 1024;
    auto storage = open(options);
    ASSERT_NE(storage, nullptr);
    int stored = 0;
    machinaedge::StorageError last;
    for (int i = 0; i < 5000; ++i) {
        const auto result =
            storage->commit(make_sample("machine-01", 60.0, std::chrono::milliseconds(i)), {});
        if (!result.ok()) {
            last = result.error();
            break;
        }
        ++stored;
    }
    ASSERT_GT(stored, 10);
    ASSERT_LT(stored, 5000) << "the size limit was never reached";
    EXPECT_EQ(last.kind, StorageErrorKind::kFull);
    EXPECT_EQ(storage->status().state, StorageState::kFailed);
    EXPECT_GE(storage->status().dropped_samples, 1U);
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM telemetry"), stored);  // nothing half-written
    EXPECT_EQ(raw().integer("SELECT COUNT(*) FROM outbox"), stored);
    EXPECT_TRUE(storage->pending_outbox(5).ok());  // reads keep working while writes fail
}

TEST_F(StorageBehaviour, CallerErrorsDoNotChangeTheHealthState) {
    auto storage = open();
    ASSERT_NE(storage, nullptr);
    machinaedge::Sample incomplete = make_sample();
    incomplete.readings.clear();
    ASSERT_FALSE(storage->commit(incomplete, {}).ok());
    EXPECT_EQ(storage->status().state, StorageState::kOk);
    EXPECT_EQ(storage->status().dropped_samples, 1U);
}

// ---------------------------------------------------------------- concurrency

TEST_F(StorageBehaviour, ConcurrentWritersAndADispatcherNeverCorruptEachOther) {
    machinaedge::StorageOptions options = default_options();
    options.busy_timeout = 5000ms;
    auto storage = open(options);
    ASSERT_NE(storage, nullptr);
    constexpr int kWriters = 4;
    constexpr int kPerWriter = 150;
    std::atomic<bool> writers_done{false};
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    for (int w = 0; w < kWriters; ++w) {
        threads.emplace_back([&, w] {
            const std::string machine = "machine-0" + std::to_string(w + 1);
            for (int i = 0; i < kPerWriter; ++i) {
                if (!storage->commit(make_sample(machine), {}).ok()) {
                    ++failures;
                }
            }
        });
    }
    std::atomic<int> marked{0};
    std::thread dispatcher([&] {  // reads and marks while writers are active
        while (!writers_done.load()) {
            const auto pending = storage->pending_outbox(20);
            if (pending.ok()) {
                for (const auto& record : pending.value()) {
                    if (!storage->mark_sent(record.id).has_value()) {
                        ++marked;
                    }
                }
            }
        }
    });
    for (auto& thread : threads) {
        thread.join();
    }
    writers_done.store(true);
    dispatcher.join();

    EXPECT_EQ(failures.load(), 0);
    const RawDatabase database = raw();
    EXPECT_EQ(database.integer("SELECT COUNT(*) FROM telemetry"), kWriters * kPerWriter);
    EXPECT_EQ(database.integer("SELECT COUNT(*) FROM outbox"), kWriters * kPerWriter);
    for (int w = 1; w <= kWriters; ++w) {
        const std::string machine = "machine-0" + std::to_string(w);
        // Sequences of one machine are exactly 0 .. n-1: no gaps, no duplicates, even under
        // contention.
        EXPECT_EQ(database.integer(
                      "SELECT MAX(sequence) + 1 - COUNT(*) FROM telemetry WHERE machine_id = '" +
                      machine + "'"),
                  0);
        EXPECT_EQ(
            database.integer("SELECT COUNT(DISTINCT sequence) FROM telemetry WHERE machine_id = '" +
                             machine + "'"),
            kPerWriter);
    }
    EXPECT_EQ(database.text("PRAGMA integrity_check"), "ok");
}

}  // namespace
