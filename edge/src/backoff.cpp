#include "machinaedge/backoff.hpp"

#include <algorithm>
#include <cstdint>

namespace machinaedge {

std::chrono::milliseconds backoff_delay(std::chrono::milliseconds base, long consecutive_failures,
                                        std::chrono::milliseconds cap) noexcept {
    // 2^40 already exceeds any realistic cap, and clamping the shift avoids undefined behaviour.
    constexpr long kMaxShift = 40;
    if (base.count() <= 0) {
        return std::chrono::milliseconds{0};
    }
    if (base >= cap) {
        return cap;
    }
    if (consecutive_failures <= 1) {
        return base;
    }
    const long shift = std::min(consecutive_failures - 1, kMaxShift);
    const std::int64_t factor = std::int64_t{1} << shift;
    const std::int64_t room = cap.count() / base.count();
    if (factor >= room) {
        return cap;
    }
    return std::min(cap, std::chrono::milliseconds{base.count() * factor});
}

}  // namespace machinaedge
