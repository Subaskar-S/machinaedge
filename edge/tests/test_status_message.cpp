#include "machinaedge/status_message.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <set>
#include <string>

#include "test_support.hpp"
namespace {
using namespace machinaedge;  // NOLINT(google-build-using-namespace)
using Json = nlohmann::json;
using namespace std::chrono_literals;
std::set<std::string> keys_of(const Json& object) {
    std::set<std::string> keys;
    for (const auto& [key, value] : object.items()) {
        keys.insert(key);
    }
    return keys;
}
std::chrono::system_clock::time_point now_time() {
    return std::chrono::system_clock::time_point{std::chrono::seconds{1796378400}};
}
TEST(StatusMessage, HasExactlyTheFieldsOfTheOnlineExample) {
    MachineLinkReport link{"machine-01", {}};
    link.link.state = LinkState::kConnected;
    link.link.last_success = now_time() - 100ms;
    const SinkStatus mqtt{SinkState::kConnected, now_time() - 1h};
    StorageStatus storage;
    storage.telemetry_rows = 1042;
    const auto text = serialize_status("gateway-01", now_time(), {link}, mqtt, storage);
    ASSERT_TRUE(text.ok());
    const Json actual = Json::parse(text.value());
    const Json example = machinaedge::testing::read_json(machinaedge::testing::repo_path(
        "contracts/examples/valid/connectivity-status.online.json"));
    EXPECT_EQ(keys_of(actual), keys_of(example));
    EXPECT_EQ(keys_of(actual.at("mqtt")), keys_of(example.at("mqtt")));
    EXPECT_EQ(keys_of(actual.at("storage")), keys_of(example.at("storage")));
    EXPECT_EQ(keys_of(actual.at("machine_links").at(0)),
              keys_of(example.at("machine_links").at(0)));
    EXPECT_EQ(actual.at("schema_version"), "1.0");
    EXPECT_EQ(actual.at("machine_links").at(0).at("last_success_at"), "2026-12-04T09:59:59.900Z");
    EXPECT_EQ(actual.at("mqtt").at("last_connected_at"), "2026-12-04T09:00:00.000Z");
}
TEST(StatusMessage, CarriesTheOutboxBacklogAndTheBrokerState) {
    StorageStatus storage;
    storage.pending_outbox = 312;
    const auto text = serialize_status("gateway-01", now_time(), {},
                                       SinkStatus{SinkState::kReconnecting, {}}, storage);
    ASSERT_TRUE(text.ok());
    const Json actual = Json::parse(text.value());
    EXPECT_EQ(actual.at("mqtt").at("state"), "reconnecting");
    EXPECT_EQ(actual.at("mqtt").at("outbox_pending"), 312);
    EXPECT_FALSE(actual.at("mqtt").contains("last_connected_at"));  // never connected
}
TEST(StatusMessage, ReportsEveryLinkAndStorageFailure) {
    MachineLinkReport degraded{"machine-01", {}};
    degraded.link.state = LinkState::kDegraded;
    degraded.link.consecutive_failures = 2;
    MachineLinkReport down{"legacy-press-02", {}};
    StorageStatus storage;
    storage.state = StorageState::kFailed;
    const auto text = serialize_status("gateway-01", now_time(), {degraded, down},
                                       SinkStatus{SinkState::kConnected, now_time()}, storage);
    ASSERT_TRUE(text.ok());
    const Json actual = Json::parse(text.value());
    ASSERT_EQ(actual.at("machine_links").size(), 2U);
    EXPECT_EQ(actual.at("machine_links").at(0).at("state"), "degraded");
    EXPECT_EQ(actual.at("machine_links").at(0).at("consecutive_failures"), 2);
    EXPECT_EQ(actual.at("machine_links").at(1).at("state"), "disconnected");
    EXPECT_FALSE(actual.at("machine_links").at(1).contains("last_success_at"));
    EXPECT_EQ(actual.at("storage").at("state"), "failed");
}
TEST(StatusMessage, RejectsMalformedIds) {
    EXPECT_FALSE(serialize_status("Bad Id", now_time(), {}, {}, {}).ok());
    EXPECT_FALSE(
        serialize_status("gateway-01", now_time(), {MachineLinkReport{"BAD", {}}}, {}, {}).ok());
}
}  // namespace
