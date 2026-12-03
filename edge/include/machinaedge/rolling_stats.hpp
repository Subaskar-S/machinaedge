#pragma once
#include <cstddef>
#include <vector>
namespace machinaedge {
/// Smallest usable window: a standard deviation needs two values.
inline constexpr std::size_t kMinRollingWindow = 2;
/// Mean and standard deviation over the most recent `capacity` values.
///
/// Updates are incremental (O(1) per value). The running sums are recomputed exactly once per
/// full turnover of the window so floating point error cannot accumulate over days of polling.
/// The deviation is the population deviation (divide by n). Not thread safe.
class RollingStats {
  public:
    explicit RollingStats(std::size_t capacity);
    void add(double value);
    [[nodiscard]] std::size_t size() const noexcept {
        return values_.size();
    }
    [[nodiscard]] std::size_t capacity() const noexcept {
        return capacity_;
    }
    /// True once `capacity` values have been seen (the warm-up is over).
    [[nodiscard]] bool full() const noexcept {
        return values_.size() == capacity_;
    }
    [[nodiscard]] double mean() const noexcept {
        return mean_;
    }
    [[nodiscard]] double stddev() const noexcept;

  private:
    void recompute() noexcept;
    std::size_t capacity_;
    std::vector<double> values_;  ///< Ring buffer once full; `head_` is the oldest value.
    std::size_t head_{0};
    std::size_t replacements_{0};
    double mean_{0.0};
    double sum_squared_deviations_{0.0};
};
}  // namespace machinaedge
