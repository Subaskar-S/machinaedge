#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace machinaedge {

enum class DataType { kUint16, kInt16, kUint32, kInt32, kFloat32 };

/// Used for both the byte order inside a register and the register order of 32-bit values.
/// For word order, kBig means the high 16-bit word sits at the lower address.
enum class Order { kBig, kLittle };

[[nodiscard]] std::optional<DataType> parse_data_type(std::string_view name) noexcept;
[[nodiscard]] std::optional<Order> parse_order(std::string_view name) noexcept;

/// Number of 16-bit registers occupied by a value of this type.
[[nodiscard]] std::size_t register_count(DataType type) noexcept;

/// How raw register words map to an engineering value: value = raw * scale + offset.
struct RegisterLayout {
    DataType data_type{DataType::kUint16};
    Order byte_order{Order::kBig};
    Order word_order{Order::kBig};
    double scale{1.0};
    double offset{0.0};
};

/// Decode registers into an engineering value.
/// Returns nullopt when the word count is wrong or the result is not a finite number
/// (for example a float32 NaN or infinity). Never clamps.
[[nodiscard]] std::optional<double> decode_register_value(const RegisterLayout& layout,
                                                          std::span<const std::uint16_t> words);

/// Inverse of decode_register_value. Integer types round to nearest and saturate at their limits,
/// like a real device. Returns nullopt for non-finite input or a float32 overflow.
[[nodiscard]] std::optional<std::vector<std::uint16_t>>
encode_register_value(const RegisterLayout& layout, double value);

}  // namespace machinaedge
