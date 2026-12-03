#include "machinaedge/id_generator.hpp"

#include <array>
#include <cstdint>

namespace machinaedge {
namespace {

constexpr std::array<char, 16> kHexDigits{'0', '1', '2', '3', '4', '5', '6', '7',
                                          '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
constexpr std::uint64_t kVersionMask = 0xFFFFFFFFFFFF0FFFULL;
constexpr std::uint64_t kVersion4 = 0x0000000000004000ULL;
constexpr std::uint64_t kVariantMask = 0x3FFFFFFFFFFFFFFFULL;
constexpr std::uint64_t kVariantRfc4122 = 0x8000000000000000ULL;
constexpr unsigned kBitsPerNibble = 4;
constexpr std::uint64_t kNibbleMask = 0xFU;

struct HexField {
    std::uint64_t value;
    unsigned nibbles;
};

void append_hex(std::string& out, HexField field) {
    for (unsigned i = field.nibbles; i > 0; --i) {
        const auto shift = (i - 1) * kBitsPerNibble;
        out.push_back(
            kHexDigits.at(static_cast<std::size_t>((field.value >> shift) & kNibbleMask)));
    }
}

/// Seed the engine with the full 19937-bit state worth of OS entropy, not one 32-bit value.
std::mt19937_64 seeded_engine() {
    std::random_device device;
    std::seed_seq sequence{device(), device(), device(), device(),
                           device(), device(), device(), device()};
    return std::mt19937_64(sequence);
}

}  // namespace

RandomUuidGenerator::RandomUuidGenerator() : engine_(seeded_engine()) {}

std::string RandomUuidGenerator::new_uuid() {
    std::uint64_t high = 0;
    std::uint64_t low = 0;
    {
        const std::scoped_lock lock(mutex_);
        high = engine_();
        low = engine_();
    }
    high = (high & kVersionMask) | kVersion4;
    low = (low & kVariantMask) | kVariantRfc4122;

    // 8-4-4-4-12 hexadecimal digits: time_low, time_mid, time_hi_and_version, clock_seq, node.
    constexpr std::size_t kUuidLength = 36;
    constexpr unsigned kTimeLowNibbles = 8;
    constexpr unsigned kGroupNibbles = 4;
    constexpr unsigned kNodeNibbles = 12;
    constexpr unsigned kTimeLowShift = 32;
    constexpr unsigned kTimeMidShift = 16;
    constexpr unsigned kClockSeqShift = 48;
    std::string text;
    text.reserve(kUuidLength);
    append_hex(text, {high >> kTimeLowShift, kTimeLowNibbles});
    text.push_back('-');
    append_hex(text, {high >> kTimeMidShift, kGroupNibbles});
    text.push_back('-');
    append_hex(text, {high, kGroupNibbles});
    text.push_back('-');
    append_hex(text, {low >> kClockSeqShift, kGroupNibbles});
    text.push_back('-');
    append_hex(text, {low, kNodeNibbles});
    return text;
}

}  // namespace machinaedge
