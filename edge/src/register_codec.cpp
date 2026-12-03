#include "machinaedge/register_codec.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

namespace machinaedge {
namespace {

constexpr std::size_t kSingleRegister = 1;
constexpr std::size_t kDoubleRegister = 2;
constexpr unsigned kBitsPerRegister = 16;
constexpr unsigned kBitsPerByte = 8;
constexpr std::uint32_t kRegisterMask = 0xFFFFU;

std::uint16_t swap_bytes(std::uint16_t word) noexcept {
    return static_cast<std::uint16_t>((word << kBitsPerByte) | (word >> kBitsPerByte));
}

struct IntegerLimits {
    double low;
    double high;
};

IntegerLimits limits_for(DataType type) noexcept {
    switch (type) {
    case DataType::kUint16:
        return {0.0, static_cast<double>(std::numeric_limits<std::uint16_t>::max())};
    case DataType::kInt16:
        return {static_cast<double>(std::numeric_limits<std::int16_t>::min()),
                static_cast<double>(std::numeric_limits<std::int16_t>::max())};
    case DataType::kUint32:
        return {0.0, static_cast<double>(std::numeric_limits<std::uint32_t>::max())};
    case DataType::kInt32:
    case DataType::kFloat32:
        break;
    }
    return {static_cast<double>(std::numeric_limits<std::int32_t>::min()),
            static_cast<double>(std::numeric_limits<std::int32_t>::max())};
}

struct WireOrder {
    Order byte;
    Order word;
};

/// Combine the registers of one value into an unsigned integer of the register width.
std::uint32_t to_unsigned(std::span<const std::uint16_t> words, WireOrder order) {
    std::array<std::uint16_t, kDoubleRegister> ordered{};
    std::size_t index = 0;
    for (const std::uint16_t word : words) {
        ordered.at(index++) = order.byte == Order::kLittle ? swap_bytes(word) : word;
    }
    if (words.size() == kDoubleRegister && order.word == Order::kLittle) {
        std::swap(ordered.at(0), ordered.at(1));
    }
    if (words.size() == kSingleRegister) {
        return ordered.at(0);
    }
    return (static_cast<std::uint32_t>(ordered.at(0)) << kBitsPerRegister) | ordered.at(1);
}

std::optional<double> raw_from_unsigned(DataType type, std::uint32_t bits) noexcept {
    switch (type) {
    case DataType::kUint16:
    case DataType::kUint32:
        return static_cast<double>(bits);
    case DataType::kInt16:
        return static_cast<double>(std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(bits)));
    case DataType::kInt32:
        return static_cast<double>(std::bit_cast<std::int32_t>(bits));
    case DataType::kFloat32: {
        const auto value = std::bit_cast<float>(bits);
        if (!std::isfinite(value)) {
            return std::nullopt;
        }
        return static_cast<double>(value);
    }
    }
    return std::nullopt;
}

std::optional<std::uint32_t> unsigned_from_raw(DataType type, double raw) noexcept {
    if (type == DataType::kFloat32) {
        const auto narrowed = static_cast<float>(raw);
        if (!std::isfinite(narrowed)) {
            return std::nullopt;
        }
        return std::bit_cast<std::uint32_t>(narrowed);
    }
    const IntegerLimits limits = limits_for(type);
    const auto rounded =
        static_cast<std::int64_t>(std::llround(std::clamp(raw, limits.low, limits.high)));
    // Two's complement wrap into the unsigned register width.
    return static_cast<std::uint32_t>(rounded);
}

}  // namespace

std::optional<DataType> parse_data_type(std::string_view name) noexcept {
    if (name == "uint16") {
        return DataType::kUint16;
    }
    if (name == "int16") {
        return DataType::kInt16;
    }
    if (name == "uint32") {
        return DataType::kUint32;
    }
    if (name == "int32") {
        return DataType::kInt32;
    }
    if (name == "float32") {
        return DataType::kFloat32;
    }
    return std::nullopt;
}

std::optional<Order> parse_order(std::string_view name) noexcept {
    if (name == "big") {
        return Order::kBig;
    }
    if (name == "little") {
        return Order::kLittle;
    }
    return std::nullopt;
}

std::size_t register_count(DataType type) noexcept {
    switch (type) {
    case DataType::kUint16:
    case DataType::kInt16:
        return kSingleRegister;
    case DataType::kUint32:
    case DataType::kInt32:
    case DataType::kFloat32:
        break;
    }
    return kDoubleRegister;
}

std::optional<double> decode_register_value(const RegisterLayout& layout,
                                            std::span<const std::uint16_t> words) {
    if (words.size() != register_count(layout.data_type)) {
        return std::nullopt;
    }
    const std::uint32_t bits = to_unsigned(words, {layout.byte_order, layout.word_order});
    const std::optional<double> raw = raw_from_unsigned(layout.data_type, bits);
    if (!raw.has_value()) {
        return std::nullopt;
    }
    const double value = (*raw * layout.scale) + layout.offset;
    if (!std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

std::optional<std::vector<std::uint16_t>> encode_register_value(const RegisterLayout& layout,
                                                                double value) {
    if (!std::isfinite(value) || layout.scale == 0.0 || !std::isfinite(layout.scale)) {
        return std::nullopt;
    }
    const double raw = (value - layout.offset) / layout.scale;
    if (!std::isfinite(raw)) {
        return std::nullopt;
    }
    const std::optional<std::uint32_t> bits = unsigned_from_raw(layout.data_type, raw);
    if (!bits.has_value()) {
        return std::nullopt;
    }
    const std::size_t width = register_count(layout.data_type);
    std::vector<std::uint16_t> words;
    if (width == kSingleRegister) {
        words.push_back(static_cast<std::uint16_t>(*bits & kRegisterMask));
    } else {
        words.push_back(static_cast<std::uint16_t>(*bits >> kBitsPerRegister));
        words.push_back(static_cast<std::uint16_t>(*bits & kRegisterMask));
        if (layout.word_order == Order::kLittle) {
            std::swap(words.at(0), words.at(1));
        }
    }
    if (layout.byte_order == Order::kLittle) {
        std::ranges::transform(words, words.begin(), swap_bytes);
    }
    return words;
}

}  // namespace machinaedge
