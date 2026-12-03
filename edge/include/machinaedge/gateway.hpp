#pragma once
#include "machinaedge/clock.hpp"
#include "machinaedge/logger.hpp"
#include "machinaedge/machine_worker.hpp"
#include "machinaedge/message_sink.hpp"
#include "machinaedge/outbox_dispatcher.hpp"
#include "machinaedge/stop_signal.hpp"
#include "machinaedge/storage.hpp"

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>
namespace machinaedge {
inline constexpr std::chrono::milliseconds kDefaultStatusInterval{5000};
inline constexpr std::chrono::milliseconds kStatusPublishTimeout{1500};
/// How often the status thread looks for a (re)connection and for the next interval.
inline constexpr std::chrono::milliseconds kStatusPollInterval{100};
inline constexpr std::chrono::minutes kPruneInterval{10};
struct GatewayTiming {
    std::chrono::milliseconds status_interval{kDefaultStatusInterval};
    DispatcherOptions dispatcher;
    std::chrono::milliseconds prune_interval{kPruneInterval};
};
/// Wiring and threads (design: one poller thread per machine, one dispatcher thread, one status
/// thread). Without a sink (no broker configured) only the pollers run: telemetry and anomalies
/// are still stored, and the outbox simply grows (requirement 4.3).
class Gateway {
  public:
    /// `storage`, `sink` (may be null), `clock` and `logger` must outlive the gateway.
    Gateway(std::string gateway_id, Storage& storage, IMessageSink* sink, const IClock& clock,
            Logger& logger, GatewayTiming timing = {});
    ~Gateway();
    Gateway(const Gateway&) = delete;
    Gateway& operator=(const Gateway&) = delete;
    Gateway(Gateway&&) = delete;
    Gateway& operator=(Gateway&&) = delete;
    /// Add a machine. Only before `start`.
    void add_machine(std::unique_ptr<MachineWorker> worker);
    /// Start all threads.
    void start();
    /// Ask every thread to stop and wait for them. Safe to call twice.
    void stop();
    [[nodiscard]] std::size_t machine_count() const noexcept {
        return workers_.size();
    }

  private:
    void dispatch_loop();
    void status_loop();
    [[nodiscard]] bool publish_status(const SinkStatus& mqtt);
    [[nodiscard]] std::string health_signature() const;
    std::string gateway_id_;
    Storage* storage_;
    IMessageSink* sink_;
    const IClock* clock_;
    Logger* logger_;
    GatewayTiming timing_;
    StopSignal stop_;
    std::vector<std::unique_ptr<MachineWorker>> workers_;
    std::vector<std::thread> threads_;
    bool started_{false};
};
}  // namespace machinaedge
