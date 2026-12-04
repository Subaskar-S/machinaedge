#pragma once
#include "machinaedge/anomaly_detector.hpp"
#include "machinaedge/clock.hpp"
#include "machinaedge/id_generator.hpp"
#include "machinaedge/latency_window.hpp"
#include "machinaedge/logger.hpp"
#include "machinaedge/machine_config.hpp"
#include "machinaedge/modbus_transport.hpp"
#include "machinaedge/poller.hpp"
#include "machinaedge/status_message.hpp"
#include "machinaedge/stop_signal.hpp"
#include "machinaedge/storage.hpp"

#include <chrono>
#include <memory>
#include <mutex>
namespace machinaedge {
/// Cycles kept for the latency percentiles, and how many cycles pass between two reports.
inline constexpr std::size_t kLatencyWindowSize = 1000;
inline constexpr std::size_t kLatencyReportEvery = 300;
/// One machine's pipeline: poll, detect anomalies, store (requirements 2.1, 4.1, 4.3).
///
/// A failed poll gives no sample, but it can still give `stale_data` or `communication_loss`
/// events, which are stored on their own. A storage failure is logged and never stops polling.
/// `step` runs on the worker's own thread; `link_report` may be called from any thread.
class MachineWorker {
  public:
    /// `storage`, `ids`, `clock` and `logger` must outlive the worker.
    MachineWorker(const MachineConfig& config, std::unique_ptr<IModbusTransport> transport,
                  Storage& storage, IIdGenerator& ids, const IClock& clock, Logger& logger);
    /// One poll cycle. Returns how long to wait before the next one.
    [[nodiscard]] std::chrono::milliseconds step();
    /// Poll until `stop` is requested.
    void run(StopSignal& stop);
    [[nodiscard]] MachineLinkReport link_report() const;
    [[nodiscard]] const std::string& machine_id() const noexcept {
        return machine_id_;
    }

  private:
    void store_sample(const Sample& sample, const std::vector<AnomalyEvent>& events);
    void note_failure(const ModbusError& error);
    void log_events(const std::vector<AnomalyEvent>& events);
    void record_cycle_latency(std::chrono::steady_clock::time_point started);
    std::string machine_id_;
    Poller poller_;
    AnomalyDetector detector_;
    Storage* storage_;
    const IClock* clock_;
    Logger* logger_;
    mutable std::mutex link_mutex_;
    LinkStatus link_snapshot_;
    LinkState last_logged_state_{LinkState::kDisconnected};
    LatencyWindow latency_{kLatencyWindowSize};
};
}  // namespace machinaedge
