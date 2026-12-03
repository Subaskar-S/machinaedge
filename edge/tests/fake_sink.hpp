#pragma once
#include "machinaedge/message_sink.hpp"

#include <chrono>
#include <mutex>
#include <string>
#include <vector>
namespace machinaedge::testing {
struct Delivered {
    std::string topic;
    std::string payload;
    bool retain{false};
};
/// In-memory broker stand-in with scripted behaviour.
///  kUp: the message arrives and is acknowledged.
///  kDown: nothing arrives, the call fails.
///  kLostAck: the message arrives but the acknowledgement is lost (the call fails), which is how a
///            duplicate delivery happens in real life.
class FakeSink final : public IMessageSink {
  public:
    enum class Mode { kUp, kDown, kLostAck };
    [[nodiscard]] std::optional<SinkError> publish(const std::string& topic,
                                                   const std::string& payload, bool retain,
                                                   std::chrono::milliseconds /*timeout*/) override {
        const std::scoped_lock lock(mutex_);
        ++attempts_;
        if (mode_ == Mode::kDown) {
            return SinkError{"broker down"};
        }
        received_.push_back({topic, payload, retain});
        if (mode_ == Mode::kLostAck) {
            return SinkError{"acknowledgement lost"};
        }
        return std::nullopt;
    }
    [[nodiscard]] SinkStatus status() const override {
        const std::scoped_lock lock(mutex_);
        return SinkStatus{
            mode_ == Mode::kDown ? SinkState::kReconnecting : SinkState::kConnected,
            std::chrono::system_clock::time_point{std::chrono::seconds{connections_}}};
    }
    void set_mode(Mode mode) {
        const std::scoped_lock lock(mutex_);
        if (mode_ == Mode::kDown && mode != Mode::kDown) {
            ++connections_;  // a new connection, like the library after a reconnect
        }
        mode_ = mode;
    }
    /// Fail the n-th publish call from now (1 = the next one) with kDown behaviour, once.
    [[nodiscard]] std::vector<Delivered> received() const {
        const std::scoped_lock lock(mutex_);
        return received_;
    }
    [[nodiscard]] int attempts() const {
        const std::scoped_lock lock(mutex_);
        return attempts_;
    }

  private:
    mutable std::mutex mutex_;
    Mode mode_{Mode::kUp};
    std::vector<Delivered> received_;
    int attempts_{0};
    int connections_{1};
};
}  // namespace machinaedge::testing
