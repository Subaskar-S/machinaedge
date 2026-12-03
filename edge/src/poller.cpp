#include "machinaedge/poller.hpp"

#include "machinaedge/backoff.hpp"

#include <algorithm>
#include <numeric>
#include <span>
#include <utility>

namespace machinaedge {
namespace {

ReadFunction function_for(std::uint8_t code) noexcept {
    return code == static_cast<std::uint8_t>(ReadFunction::kInputRegisters)
               ? ReadFunction::kInputRegisters
               : ReadFunction::kHoldingRegisters;
}

}  // namespace

std::string_view to_string(LinkState state) noexcept {
    switch (state) {
    case LinkState::kConnected:
        return "connected";
    case LinkState::kDegraded:
        return "degraded";
    case LinkState::kDisconnected:
        break;
    }
    return "disconnected";
}

std::vector<PlannedRead> plan_reads(std::vector<RegisterExtent> registers,
                                    std::uint16_t max_words) {
    std::ranges::sort(registers, [](const RegisterExtent& a, const RegisterExtent& b) {
        return std::pair{static_cast<int>(a.function), a.address} <
               std::pair{static_cast<int>(b.function), b.address};
    });
    std::vector<PlannedRead> plan;
    for (const RegisterExtent& item : registers) {
        const std::uint32_t end = static_cast<std::uint32_t>(item.address) + item.width;
        if (!plan.empty()) {
            PlannedRead& open = plan.back();
            const std::uint32_t open_end = static_cast<std::uint32_t>(open.start) + open.count;
            const std::uint32_t merged_end = std::max(open_end, end);
            if (open.function == item.function && item.address <= open_end &&
                merged_end - open.start <= max_words) {
                open.count = static_cast<std::uint16_t>(merged_end - open.start);
                continue;
            }
        }
        plan.push_back({item.function, item.address, item.width});
    }
    return plan;
}

Poller::Poller(MachineConfig config, std::unique_ptr<IModbusTransport> transport,
               const IClock& clock)
    : config_(std::move(config)), transport_(std::move(transport)), clock_(&clock) {
    std::vector<RegisterExtent> extents;
    extents.reserve(config_.registers.size());
    for (const RegisterMapping& mapping : config_.registers) {
        extents.push_back({function_for(mapping.function_code), mapping.pdu_address,
                           static_cast<std::uint16_t>(register_count(mapping.layout.data_type))});
    }
    for (const PlannedRead& read : plan_reads(std::move(extents))) {
        ReadBlock block{read.function, read.start, read.count, {}};
        for (std::size_t index = 0; index < config_.registers.size(); ++index) {
            const RegisterMapping& mapping = config_.registers.at(index);
            const auto width = static_cast<std::uint16_t>(register_count(mapping.layout.data_type));
            if (function_for(mapping.function_code) == read.function &&
                mapping.pdu_address >= read.start &&
                mapping.pdu_address + width <= read.start + read.count) {
                block.items.push_back(
                    {index, static_cast<std::uint16_t>(mapping.pdu_address - read.start)});
            }
        }
        blocks_.push_back(std::move(block));
    }
}

std::chrono::milliseconds Poller::next_delay() const noexcept {
    if (status_.consecutive_failures == 0) {
        return config_.connection.poll_interval;
    }
    return backoff_delay(config_.connection.retry_backoff, status_.consecutive_failures);
}

PollResult Poller::fail(ModbusError error) {
    ++status_.consecutive_failures;
    status_.state = status_.consecutive_failures > config_.connection.max_retries
                        ? LinkState::kDisconnected
                        : LinkState::kDegraded;
    status_.last_error = error;
    return error;
}

void Poller::record_success(std::chrono::system_clock::time_point at) {
    status_.state = LinkState::kConnected;
    status_.consecutive_failures = 0;
    status_.last_success = at;
    status_.last_error.reset();
}

std::optional<ModbusError> Poller::read_all(std::vector<std::vector<std::uint16_t>>& words) {
    if (!transport_->connected()) {
        if (auto error = transport_->connect()) {
            return error;
        }
    }
    for (const ReadBlock& block : blocks_) {
        RegisterReadResult result =
            transport_->read_registers(block.function, block.start, block.count);
        if (!result.ok()) {
            ModbusError error = result.error();
            if (requires_reconnect(error.kind)) {
                transport_->disconnect();
            }
            return error;
        }
        if (result.value().size() != block.count) {
            transport_->disconnect();
            return ModbusError{ErrorKind::kProtocol, 0,
                               "transport returned " + std::to_string(result.value().size()) +
                                   " registers, expected " + std::to_string(block.count)};
        }
        words.push_back(std::move(result).take_value());
    }
    return std::nullopt;
}

PollResult Poller::build_sample(std::chrono::system_clock::time_point at,
                                const std::vector<std::vector<std::uint16_t>>& words) const {
    Sample sample;
    sample.machine_id = config_.machine_id;
    sample.timestamp = at;
    for (std::size_t block_index = 0; block_index < blocks_.size(); ++block_index) {
        const ReadBlock& block = blocks_.at(block_index);
        const std::vector<std::uint16_t>& block_words = words.at(block_index);
        for (const BlockItem& item : block.items) {
            const RegisterMapping& mapping = config_.registers.at(item.register_index);
            const std::span<const std::uint16_t> slice =
                std::span<const std::uint16_t>(block_words)
                    .subspan(item.offset, register_count(mapping.layout.data_type));
            const std::optional<double> value = decode_register_value(mapping.layout, slice);
            if (!value) {
                return ModbusError{ErrorKind::kInvalidData, 0,
                                   "metric " + std::string(metric_name(mapping.metric)) +
                                       ": registers do not hold a finite number"};
            }
            const bool below = mapping.valid_min && *value < *mapping.valid_min;
            const bool above = mapping.valid_max && *value > *mapping.valid_max;
            sample.readings[mapping.metric] = {*value,
                                               below || above ? Quality::kSuspect : Quality::kGood};
        }
    }
    return sample;
}

PollResult Poller::poll_once() {
    const auto started = clock_->now();
    std::vector<std::vector<std::uint16_t>> words;
    words.reserve(blocks_.size());
    if (auto error = read_all(words)) {
        return fail(std::move(*error));
    }
    PollResult result = build_sample(started, words);
    if (!result.ok()) {
        return fail(result.error());
    }
    record_success(started);
    return result;
}

}  // namespace machinaedge
