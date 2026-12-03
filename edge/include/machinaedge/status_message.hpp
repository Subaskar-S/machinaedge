#pragma once
#include "machinaedge/message_sink.hpp"
#include "machinaedge/messages.hpp"
#include "machinaedge/poller.hpp"
#include "machinaedge/storage.hpp"

#include <chrono>
#include <string>
#include <string_view>
#include <vector>
namespace machinaedge {
struct MachineLinkReport {
    std::string machine_id;
    LinkStatus link;
};
/// Serialise the gateway health snapshot (connectivity-status.v1) published retained on
/// `machinaedge/{gateway_id}/status` (requirement 6.5). It carries the outbox backlog, so the
/// dashboard can show "offline, N records waiting". Rejects malformed ids.
[[nodiscard]] Serialised serialize_status(std::string_view gateway_id,
                                          std::chrono::system_clock::time_point now,
                                          const std::vector<MachineLinkReport>& links,
                                          const SinkStatus& mqtt, const StorageStatus& storage);
}  // namespace machinaedge
