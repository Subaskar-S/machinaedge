#include "machinaedge/machine_worker.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <utility>
namespace machinaedge {
namespace {
using Json = nlohmann::json;
Json event_fields(const AnomalyEvent& event) {
    Json fields{{"machine_id", event.machine_id},
                {"event_id", event.event_id},
                {"kind", to_string(event.kind)},
                {"severity", to_string(event.severity)},
                {"message", event.message}};
    if (event.metric) {
        fields.emplace("metric", std::string{metric_name(*event.metric)});
    }
    if (event.diagnosis) {
        fields.emplace("diagnosis", event.diagnosis->rule_id);
    }
    return fields;
}
}  // namespace
MachineWorker::MachineWorker(const MachineConfig& config,
                             std::unique_ptr<IModbusTransport> transport, Storage& storage,
                             IIdGenerator& ids, const IClock& clock, Logger& logger)
    : machine_id_(config.machine_id), poller_(config, std::move(transport), clock),
      detector_(config, ids), storage_(&storage), clock_(&clock), logger_(&logger),
      link_snapshot_(poller_.status()) {}
std::chrono::milliseconds MachineWorker::step() {
    // Wall time of one cycle, from the start of the Modbus read to the end of the SQLite commit.
    // It is only measured and reported; it never changes what the worker does.
    const auto started = std::chrono::steady_clock::now();
    PollResult result = poller_.poll_once();
    if (result.ok()) {
        const Sample& sample = result.value();
        const std::vector<AnomalyEvent> events = detector_.evaluate(sample);
        store_sample(sample, events);
        record_cycle_latency(started);
    } else {
        note_failure(result.error());
        const std::vector<AnomalyEvent> events =
            detector_.record_failure(clock_->now(), poller_.status().consecutive_failures);
        if (const auto error = storage_->commit_events(events)) {
            logger_->log(
                LogLevel::kError, "storage_write_failed",
                {{"machine_id", machine_id_}, {"what", "link events"}, {"error", error->message}});
        }
        log_events(events);
    }
    {
        const std::scoped_lock lock(link_mutex_);
        link_snapshot_ = poller_.status();
    }
    return poller_.next_delay();
}
void MachineWorker::store_sample(const Sample& sample, const std::vector<AnomalyEvent>& events) {
    const auto committed = storage_->commit(sample, events);
    if (!committed.ok()) {
        logger_->log(LogLevel::kError, "storage_write_failed",
                     {{"machine_id", machine_id_},
                      {"what", "sample"},
                      {"error", committed.error().message}});
    }
    log_events(events);
    const LinkState state = poller_.status().state;
    if (last_logged_state_ != state) {
        logger_->log(LogLevel::kInfo, "machine_link",
                     {{"machine_id", machine_id_}, {"state", to_string(state)}});
        last_logged_state_ = state;
    }
}
void MachineWorker::record_cycle_latency(std::chrono::steady_clock::time_point started) {
    const auto elapsed = std::chrono::steady_clock::now() - started;
    latency_.add(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count());
    if (latency_.unreported() < kLatencyReportEvery) {
        return;
    }
    latency_.mark_reported();
    logger_->log(LogLevel::kInfo, "poll_to_commit_latency",
                 {{"machine_id", machine_id_},
                  {"samples", latency_.size()},
                  {"p50_us", latency_.percentile(0.50)},
                  {"p99_us", latency_.percentile(0.99)},
                  {"max_us", latency_.max()}});
}
void MachineWorker::note_failure(const ModbusError& error) {
    const LinkStatus& status = poller_.status();
    // Log the first failure and every change of link state, not every retry: a machine that is off
    // for an hour must not flood the log.
    if (status.consecutive_failures == 1 || status.state != last_logged_state_) {
        logger_->log(LogLevel::kWarn, "poll_failed",
                     {{"machine_id", machine_id_},
                      {"state", to_string(status.state)},
                      {"consecutive_failures", status.consecutive_failures},
                      {"error_kind", to_string(error.kind)},
                      {"error", error.message}});
    }
    last_logged_state_ = status.state;
}
void MachineWorker::log_events(const std::vector<AnomalyEvent>& events) {
    for (const AnomalyEvent& event : events) {
        logger_->log(event.severity == Severity::kCritical ? LogLevel::kWarn : LogLevel::kInfo,
                     "anomaly", event_fields(event));
    }
}
void MachineWorker::run(StopSignal& stop) {
    while (!stop.requested()) {
        if (stop.wait_for(step())) {
            break;
        }
    }
}
MachineLinkReport MachineWorker::link_report() const {
    const std::scoped_lock lock(link_mutex_);
    return MachineLinkReport{machine_id_, link_snapshot_};
}
}  // namespace machinaedge
