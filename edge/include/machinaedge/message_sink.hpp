#pragma once
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
namespace machinaedge {
/// Matches connectivity-status.v1 mqtt.state.
enum class SinkState : std::uint8_t { kConnected, kReconnecting, kDisconnected };
[[nodiscard]] std::string_view to_string(SinkState state) noexcept;
struct SinkStatus {
    SinkState state{SinkState::kDisconnected};
    std::optional<std::chrono::system_clock::time_point> last_connected;
};
struct SinkError {
    std::string message;
};
/// Where outgoing messages go (the MQTT broker). An interface only so the outbox dispatcher can be
/// tested without a broker.
class IMessageSink {
  public:
    IMessageSink() = default;
    IMessageSink(const IMessageSink&) = delete;
    IMessageSink& operator=(const IMessageSink&) = delete;
    IMessageSink(IMessageSink&&) = delete;
    IMessageSink& operator=(IMessageSink&&) = delete;
    virtual ~IMessageSink() = default;
    /// Publish with QoS 1 and wait until the broker acknowledged (PUBACK) or `timeout` passed.
    /// Returns nothing only when the message was acknowledged. Must not block longer than
    /// `timeout` plus a small margin, also when the broker is down. Thread-safe.
    [[nodiscard]] virtual std::optional<SinkError> publish(const std::string& topic,
                                                           const std::string& payload, bool retain,
                                                           std::chrono::milliseconds timeout) = 0;
    [[nodiscard]] virtual SinkStatus status() const = 0;
};
}  // namespace machinaedge
