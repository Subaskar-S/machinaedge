#pragma once

#include "machinaedge/clock.hpp"
#include "machinaedge/machine_config.hpp"
#include "machinaedge/modbus_transport.hpp"
#include "machinaedge/result.hpp"
#include "machinaedge/sample.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace machinaedge {

/// connected: last poll succeeded. degraded: failing but within max_retries.
/// disconnected: never succeeded or more than max_retries consecutive failures.
enum class LinkState : std::uint8_t { kConnected, kDegraded, kDisconnected };

[[nodiscard]] std::string_view to_string(LinkState state) noexcept;

struct LinkStatus {
    LinkState state{LinkState::kDisconnected};
    int consecutive_failures{0};
    std::optional<std::chrono::system_clock::time_point> last_success;
    std::optional<ModbusError> last_error;
};

using PollResult = Result<Sample, ModbusError>;

/// A register range to read, in PDU addresses.
struct PlannedRead {
    ReadFunction function{ReadFunction::kHoldingRegisters};
    std::uint16_t start{0};
    std::uint16_t count{0};

    friend bool operator==(const PlannedRead&, const PlannedRead&) = default;
};

/// One register to be read: where it lives and how many words it occupies.
struct RegisterExtent {
    ReadFunction function{ReadFunction::kHoldingRegisters};
    std::uint16_t address{0};
    std::uint16_t width{1};
};

/// Merge registers that touch or overlap, per function code, into as few reads as possible, each at
/// most `max_words` long. Gaps are never read: unmapped registers may not exist on a real device.
/// Output is ordered by function code, then address. `max_words` must be at least the widest
/// register.
[[nodiscard]] std::vector<PlannedRead>
plan_reads(std::vector<RegisterExtent> registers,
           std::uint16_t max_words = kMaxRegistersPerRequest);

/// Polls one machine: reads every configured register, decodes it and builds a Sample.
///
/// A failed poll yields no sample (requirement 2.4). The poller does not sleep or run threads; the
/// caller waits `next_delay()` between polls, which makes the exponential backoff testable
/// with a fake transport and clock.
class Poller {
  public:
    Poller(MachineConfig config, std::unique_ptr<IModbusTransport> transport, const IClock& clock);

    /// Connect if needed, read all registers, decode. Never throws for I/O failures.
    [[nodiscard]] PollResult poll_once();

    [[nodiscard]] const LinkStatus& status() const noexcept {
        return status_;
    }
    [[nodiscard]] const MachineConfig& config() const noexcept {
        return config_;
    }

    /// poll_interval after a success; otherwise exponential backoff from retry_backoff (cap 30 s).
    [[nodiscard]] std::chrono::milliseconds next_delay() const noexcept;

    /// Number of read requests one poll issues (contiguous registers are merged).
    [[nodiscard]] std::size_t request_count() const noexcept {
        return blocks_.size();
    }

  private:
    struct BlockItem {
        std::size_t register_index;  ///< Index into config_.registers.
        std::uint16_t offset;        ///< Position of the first word inside the block.
    };
    struct ReadBlock {
        ReadFunction function;
        std::uint16_t start;
        std::uint16_t count;
        std::vector<BlockItem> items;
    };

    [[nodiscard]] std::optional<ModbusError>
    read_all(std::vector<std::vector<std::uint16_t>>& words);
    [[nodiscard]] PollResult
    build_sample(std::chrono::system_clock::time_point at,
                 const std::vector<std::vector<std::uint16_t>>& words) const;
    [[nodiscard]] PollResult fail(ModbusError error);
    void record_success(std::chrono::system_clock::time_point at);

    MachineConfig config_;
    std::unique_ptr<IModbusTransport> transport_;
    const IClock* clock_;  ///< Not owned; must outlive the poller.
    std::vector<ReadBlock> blocks_;
    LinkStatus status_;
};

}  // namespace machinaedge
