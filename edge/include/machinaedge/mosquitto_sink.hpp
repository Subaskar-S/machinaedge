#pragma once
#include "machinaedge/clock.hpp"
#include "machinaedge/message_sink.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
namespace machinaedge {
inline constexpr std::uint16_t kDefaultMqttPort = 1883;
inline constexpr int kDefaultKeepaliveSeconds = 15;
inline constexpr int kMinReconnectDelaySeconds = 1;
inline constexpr int kMaxReconnectDelaySeconds = 30;
struct MqttOptions {
    std::string host;
    std::uint16_t port{kDefaultMqttPort};
    std::string client_id;
    std::optional<std::string> username;
    std::optional<std::string> password;
    int keepalive_seconds{kDefaultKeepaliveSeconds};
};
/// MQTT publisher on libmosquitto (ADR 0002). `publish` returns only after the broker's PUBACK
/// (the library's `on_publish` callback for QoS 1). The library thread reconnects by itself with
/// exponential backoff (`mosquitto_reconnect_delay_set`, 1 s doubling to 30 s) and, while the
/// broker is down, `publish` fails at once instead of blocking, so polling and storage never wait
/// for the network.
class MosquittoSink final : public IMessageSink {
  public:
    /// Starts connecting in the background. `clock` must outlive the sink. Returns null and fills
    /// `error` when the client cannot be created at all.
    [[nodiscard]] static std::unique_ptr<MosquittoSink>
    start(const MqttOptions& options, const IClock& clock, std::string& error);
    ~MosquittoSink() override;
    MosquittoSink(const MosquittoSink&) = delete;
    MosquittoSink& operator=(const MosquittoSink&) = delete;
    MosquittoSink(MosquittoSink&&) = delete;
    MosquittoSink& operator=(MosquittoSink&&) = delete;
    [[nodiscard]] std::optional<SinkError> publish(const std::string& topic,
                                                   const std::string& payload, bool retain,
                                                   std::chrono::milliseconds timeout) override;
    [[nodiscard]] SinkStatus status() const override;
    struct Impl;
    struct PassKey {
        explicit PassKey() = default;
    };
    MosquittoSink(PassKey, std::unique_ptr<Impl> impl);

  private:
    std::unique_ptr<Impl> impl_;
};
}  // namespace machinaedge
