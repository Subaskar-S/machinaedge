#pragma once

#include <chrono>

namespace machinaedge {

inline constexpr std::chrono::milliseconds kMaxBackoff{30000};

/// Delay before retrying after `consecutive_failures` failed attempts:
/// base * 2^(failures - 1), never above `cap`. Zero or fewer failures return `base`.
/// Overflow-safe for any input.
[[nodiscard]] std::chrono::milliseconds
backoff_delay(std::chrono::milliseconds base, long consecutive_failures,
              std::chrono::milliseconds cap = kMaxBackoff) noexcept;

}  // namespace machinaedge
