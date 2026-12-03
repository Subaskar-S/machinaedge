#include "machinaedge/address.hpp"

namespace machinaedge {
namespace {

constexpr std::int64_t kFiveDigitFirst = 40001;
constexpr std::int64_t kFiveDigitLast = 49999;
constexpr std::int64_t kSixDigitFirst = 400001;
constexpr std::int64_t kSixDigitLast = 465536;

}  // namespace

std::optional<AddressConvention> parse_address_convention(std::string_view name) noexcept {
    if (name == "pdu") {
        return AddressConvention::kPdu;
    }
    if (name == "modicon_4xxxx") {
        return AddressConvention::kModicon4xxxx;
    }
    return std::nullopt;
}

std::optional<std::uint16_t> to_pdu_address(AddressConvention convention,
                                            std::int64_t address) noexcept {
    switch (convention) {
    case AddressConvention::kPdu:
        if (address >= 0 && address <= kMaxPduAddress) {
            return static_cast<std::uint16_t>(address);
        }
        return std::nullopt;
    case AddressConvention::kModicon4xxxx:
        if (address >= kFiveDigitFirst && address <= kFiveDigitLast) {
            return static_cast<std::uint16_t>(address - kFiveDigitFirst);
        }
        if (address >= kSixDigitFirst && address <= kSixDigitLast) {
            return static_cast<std::uint16_t>(address - kSixDigitFirst);
        }
        return std::nullopt;
    }
    return std::nullopt;
}

}  // namespace machinaedge
