#include "machinaedge/outbox_dispatcher.hpp"

#include "machinaedge/backoff.hpp"

#include <algorithm>
#include <utility>
namespace machinaedge {
std::string_view to_string(SinkState state) noexcept {
    switch (state) {
    case SinkState::kConnected:
        return "connected";
    case SinkState::kReconnecting:
        return "reconnecting";
    case SinkState::kDisconnected:
        break;
    }
    return "disconnected";
}
OutboxDispatcher::OutboxDispatcher(Storage& storage, IMessageSink& sink, DispatcherOptions options)
    : storage_(&storage), sink_(&sink), options_(options) {
    options_.batch_size = std::max<std::size_t>(options_.batch_size, 1);
}
DrainReport OutboxDispatcher::drain_once() {
    DrainReport report;
    batch_was_full_ = false;
    auto pending = storage_->pending_outbox(options_.batch_size);
    if (!pending.ok()) {
        ++consecutive_failures_;
        report.error = "cannot read outbox: " + pending.error().message;
        return report;
    }
    const auto rows = std::move(pending).take_value();
    for (const OutboxRecord& row : rows) {
        if (auto error = sink_->publish(row.topic, row.payload_json, false, options_.ack_timeout)) {
            ++consecutive_failures_;
            report.error = "publish " + row.message_id + " failed: " + error->message;
            return report;  // keep the order: this row goes first next time
        }
        if (auto error = storage_->mark_sent(row.id)) {
            // The broker has it, we could not record that. It is published again later; harmless.
            ++consecutive_failures_;
            report.error = "cannot mark " + row.message_id + " as sent: " + error->message;
            return report;
        }
        ++report.sent;
    }
    consecutive_failures_ = 0;
    batch_was_full_ = rows.size() >= options_.batch_size;
    return report;
}
std::chrono::milliseconds OutboxDispatcher::next_delay() const noexcept {
    if (consecutive_failures_ > 0) {
        return backoff_delay(options_.backoff_base, consecutive_failures_);
    }
    return batch_was_full_ ? std::chrono::milliseconds{0} : kIdleDispatchDelay;
}
}  // namespace machinaedge
