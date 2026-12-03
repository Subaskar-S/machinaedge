#pragma once

#include "machinaedge/clock.hpp"
#include "machinaedge/modbus_transport.hpp"

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace machinaedge::testing {

class ManualClock final : public IClock {
  public:
    explicit ManualClock(std::chrono::system_clock::time_point start =
                             std::chrono::system_clock::time_point{
                                 std::chrono::seconds{1796378400}})  // 2026-12-04T10:00:00Z
        : now_(start) {}
    [[nodiscard]] std::chrono::system_clock::time_point now() const override {
        return now_;
    }
    void advance(std::chrono::milliseconds amount) {
        now_ += amount;
    }

  private:
    std::chrono::system_clock::time_point now_;
};

struct ReadCall {
    ReadFunction function;
    std::uint16_t address;
    std::uint16_t count;
};

/// In-memory transport. Register contents come from a memory map; failures are scripted per call.
class FakeTransport final : public IModbusTransport {
  public:
    using Behaviour = std::function<std::optional<ModbusError>()>;

    /// Words returned for any read are taken from `memory` (address -> value); unknown addresses
    /// read 0.
    void set_register(ReadFunction function, std::uint16_t address, std::uint16_t value) {
        const auto key = (static_cast<std::uint32_t>(function) << 16U) | address;
        memory_.emplace_back(key, value);
    }

    void fail_next_connects(int count, ModbusError error) {
        connect_failures_ = count;
        connect_error_ = std::move(error);
    }
    void fail_next_reads(std::deque<ModbusError> errors) {
        read_failures_ = std::move(errors);
    }

    [[nodiscard]] std::optional<ModbusError> connect() override {
        ++connect_calls;
        if (connect_failures_ > 0) {
            --connect_failures_;
            return connect_error_;
        }
        connected_ = true;
        return std::nullopt;
    }
    void disconnect() noexcept override {
        ++disconnect_calls;
        connected_ = false;
    }
    [[nodiscard]] bool connected() const noexcept override {
        return connected_;
    }

    [[nodiscard]] RegisterReadResult read_registers(ReadFunction function, std::uint16_t address,
                                                    std::uint16_t count) override {
        calls.push_back({function, address, count});
        if (!read_failures_.empty()) {
            ModbusError error = read_failures_.front();
            read_failures_.pop_front();
            if (requires_reconnect(error.kind)) {
                connected_ = false;
            }
            return error;
        }
        std::vector<std::uint16_t> words(count, 0);
        for (std::uint16_t i = 0; i < count; ++i) {
            const auto key = (static_cast<std::uint32_t>(function) << 16U) |
                             static_cast<std::uint16_t>(address + i);
            for (const auto& [stored_key, value] : memory_) {
                if (stored_key == key) {
                    words.at(i) = value;
                }
            }
        }
        return words;
    }

    int connect_calls{0};
    int disconnect_calls{0};
    std::vector<ReadCall> calls;

  private:
    bool connected_{false};
    int connect_failures_{0};
    ModbusError connect_error_;
    std::deque<ModbusError> read_failures_;
    std::vector<std::pair<std::uint32_t, std::uint16_t>> memory_;
};

}  // namespace machinaedge::testing
