#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
namespace machinaedge {
/// The most recent `capacity` durations in microseconds, with exact percentiles.
///
/// Used to report how long one poll cycle takes from the start of the Modbus read to the end of
/// the SQLite commit. Not thread safe: each machine worker owns one.
class LatencyWindow {
  public:
    explicit LatencyWindow(std::size_t capacity);
    void add(std::int64_t micros);
    /// Number of values currently held (at most `capacity`).
    [[nodiscard]] std::size_t size() const noexcept {
        return values_.size();
    }
    /// Values added since the last `take_reported()`.
    [[nodiscard]] std::size_t unreported() const noexcept {
        return unreported_;
    }
    void mark_reported() noexcept {
        unreported_ = 0;
    }
    /// Nearest-rank percentile, `fraction` in [0, 1]. 0 for an empty window.
    [[nodiscard]] std::int64_t percentile(double fraction) const;
    [[nodiscard]] std::int64_t max() const;

  private:
    std::size_t capacity_;
    std::vector<std::int64_t> values_;  ///< Ring buffer once full; `head_` is the oldest.
    std::size_t head_{0};
    std::size_t unreported_{0};
};
}  // namespace machinaedge
