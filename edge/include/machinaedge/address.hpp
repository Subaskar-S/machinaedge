#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace machinaedge {

/// How register addresses are written in a machine config (see docs/modbus-conventions.md).
enum class AddressConvention {
    kPdu,          ///< Zero-based address exactly as sent on the wire.
    kModicon4xxxx  ///< Manual style holding-register reference: 40001-49999 or 400001-465536.
};

[[nodiscard]] std::optional<AddressConvention>
parse_address_convention(std::string_view name) noexcept;

inline constexpr std::int64_t kMaxPduAddress = 65535;

/// Convert an address written in `convention` to the zero-based PDU address.
/// Returns nullopt when the value is outside the range of that convention.
/// 40001 and 400001 both map to PDU address 0.
[[nodiscard]] std::optional<std::uint16_t> to_pdu_address(AddressConvention convention,
                                                          std::int64_t address) noexcept;

}  // namespace machinaedge
