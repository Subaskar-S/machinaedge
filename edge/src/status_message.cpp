#include "machinaedge/status_message.hpp"

#include "machinaedge/text_checks.hpp"
#include "machinaedge/time_format.hpp"

#include <nlohmann/json.hpp>

#include <utility>
namespace machinaedge {
namespace {
using Json = nlohmann::json;
constexpr std::string_view kSchemaVersion = "1.0";
Json link_json(const MachineLinkReport& report) {
    Json link{{"machine_id", report.machine_id},
              {"state", to_string(report.link.state)},
              {"consecutive_failures", report.link.consecutive_failures}};
    if (report.link.last_success) {
        link.emplace("last_success_at", format_utc_timestamp(*report.link.last_success));
    }
    return link;
}
}  // namespace
Serialised serialize_status(std::string_view gateway_id, std::chrono::system_clock::time_point now,
                            const std::vector<MachineLinkReport>& links, const SinkStatus& mqtt,
                            const StorageStatus& storage) {
    if (!is_identifier(gateway_id)) {
        return SerialisationError{"gateway_id is not a valid identifier"};
    }
    Json machine_links = Json::array();
    for (const MachineLinkReport& report : links) {
        if (!is_identifier(report.machine_id)) {
            return SerialisationError{"machine_id is not a valid identifier"};
        }
        machine_links.push_back(link_json(report));
    }
    Json mqtt_json{{"state", to_string(mqtt.state)}, {"outbox_pending", storage.pending_outbox}};
    if (mqtt.last_connected) {
        mqtt_json.emplace("last_connected_at", format_utc_timestamp(*mqtt.last_connected));
    }
    Json document{
        {"schema_version", kSchemaVersion},
        {"gateway_id", gateway_id},
        {"timestamp", format_utc_timestamp(now)},
        {"machine_links", std::move(machine_links)},
        {"mqtt", std::move(mqtt_json)},
        {"storage",
         {{"state", to_string(storage.state)}, {"telemetry_rows", storage.telemetry_rows}}}};
    return document.dump();
}
}  // namespace machinaedge
