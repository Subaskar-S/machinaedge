#include "machinaedge/gateway.hpp"

#include "machinaedge/status_message.hpp"

#include <nlohmann/json.hpp>

#include <utility>
namespace machinaedge {
namespace {
constexpr std::string_view kTopicPrefix = "machinaedge";
std::string status_topic(const std::string& gateway_id) {
    return std::string{kTopicPrefix} + "/" + gateway_id + "/status";
}
}  // namespace
Gateway::Gateway(std::string gateway_id, Storage& storage, IMessageSink* sink, const IClock& clock,
                 Logger& logger, GatewayTiming timing)
    : gateway_id_(std::move(gateway_id)), storage_(&storage), sink_(sink), clock_(&clock),
      logger_(&logger), timing_(timing) {}
Gateway::~Gateway() {
    try {
        stop();
    } catch (...) {  // NOLINT(bugprone-empty-catch): a destructor must not throw; logging failed
    }
}
void Gateway::add_machine(std::unique_ptr<MachineWorker> worker) {
    if (!started_ && worker) {
        workers_.push_back(std::move(worker));
    }
}
void Gateway::start() {
    if (started_) {
        return;
    }
    started_ = true;
    for (const auto& worker : workers_) {
        MachineWorker* machine = worker.get();
        threads_.emplace_back([this, machine] { machine->run(stop_); });
    }
    if (sink_ != nullptr) {
        threads_.emplace_back([this] { dispatch_loop(); });
        threads_.emplace_back([this] { status_loop(); });
    }
    logger_->log(
        LogLevel::kInfo, "gateway_started",
        {{"gateway_id", gateway_id_}, {"machines", workers_.size()}, {"mqtt", sink_ != nullptr}});
}
void Gateway::stop() {
    stop_.request();
    for (std::thread& thread : threads_) {
        if (thread.joinable()) {
            thread.join();
        }
    }
    if (started_ && !threads_.empty()) {
        logger_->log(LogLevel::kInfo, "gateway_stopped", {{"gateway_id", gateway_id_}});
    }
    threads_.clear();
}
void Gateway::dispatch_loop() {
    OutboxDispatcher dispatcher(*storage_, *sink_, timing_.dispatcher);
    auto next_prune = clock_->now() + timing_.prune_interval;
    bool was_failing = false;
    while (!stop_.requested()) {
        const DrainReport report = dispatcher.drain_once();
        const bool failing = report.error.has_value();
        if (failing && !was_failing) {  // log the change, not every retry
            logger_->log(LogLevel::kWarn, "outbox_delivery_failed", {{"error", *report.error}});
        } else if (!failing && was_failing) {
            logger_->log(LogLevel::kInfo, "outbox_delivery_restored", {{"sent", report.sent}});
        }
        was_failing = failing;
        if (clock_->now() >= next_prune) {
            next_prune = clock_->now() + timing_.prune_interval;
            const auto removed = storage_->prune_sent_outbox(clock_->now() - kSentRetention);
            if (!removed.ok()) {
                logger_->log(LogLevel::kWarn, "outbox_prune_failed",
                             {{"error", removed.error().message}});
            }
        }
        if (stop_.wait_for(dispatcher.next_delay())) {
            break;
        }
    }
}
bool Gateway::publish_status(const SinkStatus& mqtt) {
    std::vector<MachineLinkReport> links;
    links.reserve(workers_.size());
    for (const auto& worker : workers_) {
        links.push_back(worker->link_report());
    }
    const auto document =
        serialize_status(gateway_id_, clock_->now(), links, mqtt, storage_->status());
    if (!document.ok()) {
        logger_->log(LogLevel::kError, "status_invalid", {{"error", document.error().message}});
        return false;
    }
    return !sink_->publish(status_topic(gateway_id_), document.value(), true,
                           kStatusPublishTimeout);
}
std::string Gateway::health_signature() const {
    // What a reader of the status cares about changing at once: link states and storage health.
    // The outbox backlog changes every second and is left out; the interval covers it.
    std::string signature{to_string(storage_->status().state)};
    for (const auto& worker : workers_) {
        const MachineLinkReport report = worker->link_report();
        signature += '|' + report.machine_id + ':' + std::string{to_string(report.link.state)};
    }
    return signature;
}
void Gateway::status_loop() {
    // The status is retained on the broker, so a stale one would stay visible until the next
    // interval. Therefore it is built only from a snapshot taken while the broker is connected, a
    // (re)connection is announced at once, and so is any change of a link or storage state (the
    // first snapshot is taken before the first poll finished and says "disconnected").
    std::optional<std::chrono::system_clock::time_point> announced_connection;
    std::string announced_health;
    auto next_due = std::chrono::steady_clock::now();
    while (!stop_.requested()) {
        const SinkStatus mqtt = sink_->status();
        if (mqtt.state == SinkState::kConnected) {
            const std::string health = health_signature();
            const bool changed =
                mqtt.last_connected != announced_connection || health != announced_health;
            if ((changed || std::chrono::steady_clock::now() >= next_due) && publish_status(mqtt)) {
                announced_connection = mqtt.last_connected;
                announced_health = health;
                next_due = std::chrono::steady_clock::now() + timing_.status_interval;
            }
        }
        if (stop_.wait_for(kStatusPollInterval)) {
            break;
        }
    }
}
}  // namespace machinaedge
