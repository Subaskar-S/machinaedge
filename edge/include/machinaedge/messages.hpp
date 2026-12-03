#pragma once

#include "machinaedge/anomaly.hpp"
#include "machinaedge/result.hpp"
#include "machinaedge/sample.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace machinaedge {

/// Identity of one telemetry message (telemetry.v1).
struct TelemetryEnvelope {
    std::string message_id;  ///< UUID.
    std::string gateway_id;
    std::uint64_t sequence{0};
};

/// Serialise to a telemetry.v1 JSON document. The error text names the first rule that failed, so a
/// document that violates the contract can never be produced: missing required metrics, non-finite
/// numbers, malformed ids.
struct SerialisationError {
    std::string message;
};
using Serialised = Result<std::string, SerialisationError>;
[[nodiscard]] Serialised serialize_telemetry(const TelemetryEnvelope& envelope,
                                             const Sample& sample);

/// Serialise to an anomaly-event.v1 JSON document. Rejects events that miss fields required by
/// their kind (metric, value and threshold), non-finite numbers and malformed ids.
[[nodiscard]] Serialised serialize_anomaly(std::string_view gateway_id, const AnomalyEvent& event);

}  // namespace machinaedge
