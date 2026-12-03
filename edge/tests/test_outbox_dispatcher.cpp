#include "machinaedge/outbox_dispatcher.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "fake_sink.hpp"
#include "storage_test_support.hpp"
#include "test_support.hpp"
namespace {
using namespace machinaedge;           // NOLINT(google-build-using-namespace)
using namespace machinaedge::testing;  // NOLINT(google-build-using-namespace)
using namespace std::chrono_literals;
using Mode = FakeSink::Mode;
class DispatcherTest : public ::testing::Test {
  protected:
    void SetUp() override {
        auto opened = Storage::open(scratch.file("gateway.db"), default_options(), clock, ids);
        ASSERT_TRUE(opened.ok());
        storage = std::move(opened).take_value();
    }
    void store_samples(int count) {
        for (int i = 0; i < count; ++i) {
            ASSERT_TRUE(storage->commit(make_sample("machine-01", 60.0 + i), {}).ok());
        }
    }
    [[nodiscard]] std::vector<std::string> pending_ids() {
        const auto pending = storage->pending_outbox(100000);  // keep alive: value() borrows
        std::vector<std::string> found;
        for (const auto& row : pending.value()) {
            found.push_back(row.message_id);
        }
        return found;
    }
    ScratchDirectory scratch;
    ManualClock clock;
    SequentialIds ids;
    std::unique_ptr<Storage> storage;
    FakeSink sink;
};
std::string message_id_of(const Delivered& delivered) {
    return nlohmann::json::parse(delivered.payload).at("message_id").get<std::string>();
}
TEST_F(DispatcherTest, PublishesPendingRowsOldestFirstAndMarksThemSent) {
    store_samples(3);
    const auto expected = pending_ids();
    OutboxDispatcher dispatcher(*storage, sink);
    const DrainReport report = dispatcher.drain_once();
    EXPECT_EQ(report.sent, 3U);
    EXPECT_FALSE(report.error.has_value());
    EXPECT_TRUE(pending_ids().empty());
    const auto received = sink.received();
    ASSERT_EQ(received.size(), 3U);
    for (std::size_t i = 0; i < received.size(); ++i) {
        EXPECT_EQ(message_id_of(received.at(i)), expected.at(i));
        EXPECT_EQ(received.at(i).topic, "machinaedge/machine-01/telemetry");
        EXPECT_FALSE(received.at(i).retain);
    }
}
TEST_F(DispatcherTest, NothingPendingMeansNothingPublished) {
    OutboxDispatcher dispatcher(*storage, sink);
    EXPECT_EQ(dispatcher.drain_once().sent, 0U);
    EXPECT_EQ(sink.attempts(), 0);
    EXPECT_EQ(dispatcher.next_delay(), kIdleDispatchDelay);
}
// Requirement 6.1: a row is marked sent only after the broker acknowledged it.
TEST_F(DispatcherTest, ARowStaysPendingWhenTheBrokerDoesNotAcknowledge) {
    store_samples(2);
    sink.set_mode(Mode::kDown);
    OutboxDispatcher dispatcher(*storage, sink);
    const DrainReport report = dispatcher.drain_once();
    EXPECT_EQ(report.sent, 0U);
    ASSERT_TRUE(report.error.has_value());
    EXPECT_EQ(pending_ids().size(), 2U);
}
TEST_F(DispatcherTest, ALostAcknowledgementKeepsTheRowAndTheNextDrainRepublishesIt) {
    store_samples(1);
    sink.set_mode(Mode::kLostAck);
    OutboxDispatcher dispatcher(*storage, sink);
    EXPECT_TRUE(dispatcher.drain_once().error.has_value());
    EXPECT_EQ(pending_ids().size(), 1U);
    sink.set_mode(Mode::kUp);
    EXPECT_EQ(dispatcher.drain_once().sent, 1U);
    const auto received = sink.received();
    ASSERT_EQ(received.size(), 2U);  // a duplicate delivery, same message_id
    EXPECT_EQ(message_id_of(received.at(0)), message_id_of(received.at(1)));
    EXPECT_TRUE(pending_ids().empty());
}
// The broker has the message but the gateway cannot record that (database locked): the row stays
// pending and is published again later, which consumers tolerate. It must not be reported as sent.
TEST_F(DispatcherTest, ARowThatCannotBeMarkedSentStaysPendingAndIsReported) {
    store_samples(2);
    OutboxDispatcher dispatcher(*storage, sink);
    const RawDatabase locker(scratch.file("gateway.db"), true);
    ASSERT_EQ(locker.exec("BEGIN IMMEDIATE"), SQLITE_OK);  // another writer holds the lock
    const DrainReport blocked = dispatcher.drain_once();
    EXPECT_EQ(blocked.sent, 0U);
    ASSERT_TRUE(blocked.error.has_value());
    EXPECT_NE(blocked.error->find("cannot mark"), std::string::npos);
    EXPECT_GE(dispatcher.consecutive_failures(), 1);
    ASSERT_EQ(locker.exec("ROLLBACK"), SQLITE_OK);
    EXPECT_EQ(pending_ids().size(), 2U);
    EXPECT_EQ(dispatcher.drain_once().sent, 2U);  // after the lock is gone it catches up
    EXPECT_GE(sink.received().size(), 3U);        // the first row went out twice
}
TEST_F(DispatcherTest, TheDrainStopsAtTheFirstFailureSoOrderIsKept) {
    store_samples(5);
    OutboxDispatcher dispatcher(*storage, sink, DispatcherOptions{2, 2000ms, 500ms});
    EXPECT_EQ(dispatcher.drain_once().sent, 2U);  // batch limit
    sink.set_mode(Mode::kDown);
    EXPECT_EQ(dispatcher.drain_once().sent, 0U);
    sink.set_mode(Mode::kUp);
    const auto before = pending_ids();
    ASSERT_EQ(before.size(), 3U);
    EXPECT_EQ(dispatcher.drain_once().sent, 2U);
    const auto received = sink.received();
    EXPECT_EQ(message_id_of(received.at(2)), before.at(0));  // oldest pending went first
}
TEST_F(DispatcherTest, DelayGrowsWhileFailingAndResetsAfterASuccess) {
    store_samples(1);
    sink.set_mode(Mode::kDown);
    OutboxDispatcher dispatcher(*storage, sink);
    std::vector<std::chrono::milliseconds> delays;
    for (int i = 0; i < 9; ++i) {
        (void)dispatcher.drain_once();
        delays.push_back(dispatcher.next_delay());
    }
    EXPECT_EQ(delays.at(0), 500ms);
    EXPECT_EQ(delays.at(1), 1000ms);
    EXPECT_EQ(delays.at(2), 2000ms);
    EXPECT_EQ(delays.back(), 30000ms);  // capped
    sink.set_mode(Mode::kUp);
    (void)dispatcher.drain_once();
    EXPECT_EQ(dispatcher.consecutive_failures(), 0);
    EXPECT_EQ(dispatcher.next_delay(), kIdleDispatchDelay);
}
TEST_F(DispatcherTest, AFullBatchMeansNoWaitBeforeTheNextOne) {
    store_samples(4);
    OutboxDispatcher dispatcher(*storage, sink, DispatcherOptions{2, 2000ms, 500ms});
    (void)dispatcher.drain_once();
    EXPECT_EQ(dispatcher.next_delay(), 0ms);
}
TEST_F(DispatcherTest, AnomalyRowsAreDeliveredOnTheirOwnTopic) {
    ASSERT_TRUE(
        storage->commit(make_sample(), std::vector{make_anomaly(uuid_with_suffix(7))}).ok());
    OutboxDispatcher dispatcher(*storage, sink);
    EXPECT_EQ(dispatcher.drain_once().sent, 2U);
    std::set<std::string> topics;
    for (const auto& delivered : sink.received()) {
        topics.insert(delivered.topic);
    }
    EXPECT_EQ(topics, (std::set<std::string>{"machinaedge/machine-01/telemetry",
                                             "machinaedge/machine-01/anomaly"}));
}
// Property P6: whatever the broker does (down, acknowledgement lost, up) and however the gateway
// restarts in between, once the broker is reachable again every stored message reaches it, rows
// are first delivered in storage order, and nothing is marked sent without an acknowledgement.
TEST_F(DispatcherTest, P6_NoMessageIsLostAcrossBrokerOutagesAndRestarts) {
    std::mt19937 engine(6);  // fixed seed: deterministic
    const auto draw = [&engine](int upper) {
        return std::uniform_int_distribution<int>(0, upper)(engine);
    };
    std::vector<std::string> stored_order;
    auto dispatcher = std::make_unique<OutboxDispatcher>(*storage, sink);
    for (int step = 0; step < 400; ++step) {
        const int action = draw(9);
        if (action <= 3) {
            const auto before = pending_ids().size();
            ASSERT_TRUE(storage->commit(make_sample("machine-01", 60.0 + draw(20)), {}).ok());
            const auto after = pending_ids();
            ASSERT_EQ(after.size(), before + 1);
            stored_order.push_back(after.back());
        } else if (action <= 6) {
            const int roll = draw(3);  // down 25%, lost acknowledgement 25%, up 50%
            Mode mode = Mode::kUp;
            if (roll == 0) {
                mode = Mode::kDown;
            } else if (roll == 1) {
                mode = Mode::kLostAck;
            }
            sink.set_mode(mode);
            (void)dispatcher->drain_once();
        } else if (action == 7) {
            // Restart: a new storage object on the same file and a new dispatcher.
            dispatcher.reset();
            storage.reset();
            auto reopened =
                Storage::open(scratch.file("gateway.db"), default_options(), clock, ids);
            ASSERT_TRUE(reopened.ok());
            storage = std::move(reopened).take_value();
            dispatcher = std::make_unique<OutboxDispatcher>(*storage, sink);
        }
    }
    sink.set_mode(Mode::kUp);
    for (int round = 0; round < 20 && !pending_ids().empty(); ++round) {
        (void)dispatcher->drain_once();
    }
    ASSERT_TRUE(pending_ids().empty());
    std::vector<std::string> first_seen;
    std::set<std::string> seen;
    for (const auto& delivered : sink.received()) {
        const auto id = message_id_of(delivered);
        if (seen.insert(id).second) {
            first_seen.push_back(id);
        }
    }
    EXPECT_EQ(first_seen, stored_order);  // nothing lost, nothing reordered
    EXPECT_GT(stored_order.size(), 50U);
    EXPECT_GT(sink.received().size(), stored_order.size());  // duplicates really happened
}
}  // namespace
