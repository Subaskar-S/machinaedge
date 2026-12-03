#pragma once
#include "machinaedge/clock.hpp"
#include "machinaedge/message_sink.hpp"
#include "machinaedge/storage.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
namespace machinaedge {
inline constexpr std::size_t kDefaultOutboxBatch = 50;
inline constexpr std::chrono::milliseconds kDefaultAckTimeout{2000};
inline constexpr std::chrono::milliseconds kDefaultDispatchBackoff{500};
inline constexpr std::chrono::milliseconds kIdleDispatchDelay{200};
/// Sent rows are kept this long (design: "sent outbox rows older than 24 hours are deleted").
inline constexpr std::chrono::hours kSentRetention{24};
struct DispatcherOptions {
    std::size_t batch_size{kDefaultOutboxBatch};
    std::chrono::milliseconds ack_timeout{kDefaultAckTimeout};
    std::chrono::milliseconds backoff_base{kDefaultDispatchBackoff};
};
struct DrainReport {
    std::size_t sent{0};
    /// Why the drain stopped early, if it did. The row stays unsent and is retried first.
    std::optional<std::string> error;
};
/// Delivers outbox rows to the broker, oldest first, and marks a row sent only after the broker
/// acknowledged it (requirement 6.1). It stops at the first failure so order is kept. A crash
/// between acknowledgement and `mark_sent` re-publishes the row later; consumers de-duplicate on
/// `message_id`. It does not sleep or run threads: the caller waits `next_delay()` between calls.
/// Not thread safe; one dispatcher thread owns it.
class OutboxDispatcher {
  public:
    /// `storage` and `sink` must outlive the dispatcher.
    OutboxDispatcher(Storage& storage, IMessageSink& sink, DispatcherOptions options = {});
    /// Publish pending rows, at most `batch_size`.
    [[nodiscard]] DrainReport drain_once();
    /// 0 after a full batch (more is waiting), a short idle delay when drained, exponential
    /// backoff (capped at 30 s) while failing.
    [[nodiscard]] std::chrono::milliseconds next_delay() const noexcept;
    [[nodiscard]] long consecutive_failures() const noexcept {
        return consecutive_failures_;
    }

  private:
    Storage* storage_;
    IMessageSink* sink_;
    DispatcherOptions options_;
    long consecutive_failures_{0};
    bool batch_was_full_{false};
};
}  // namespace machinaedge
