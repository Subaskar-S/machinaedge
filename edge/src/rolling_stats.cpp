#include "machinaedge/rolling_stats.hpp"

#include <algorithm>
#include <cmath>
namespace machinaedge {
RollingStats::RollingStats(std::size_t capacity)
    : capacity_(std::max(capacity, kMinRollingWindow)) {
    values_.reserve(capacity_);
}
void RollingStats::add(double value) {
    if (values_.size() < capacity_) {
        // Welford update while the window fills.
        values_.push_back(value);
        const double delta = value - mean_;
        mean_ += delta / static_cast<double>(values_.size());
        sum_squared_deviations_ += delta * (value - mean_);
        return;
    }
    // Replace the oldest value (window size n is constant).
    const double oldest = values_.at(head_);
    values_.at(head_) = value;
    head_ = (head_ + 1) % capacity_;
    const double delta = value - oldest;
    const double new_mean = mean_ + (delta / static_cast<double>(capacity_));
    sum_squared_deviations_ += delta * ((value - new_mean) + (oldest - mean_));
    mean_ = new_mean;
    sum_squared_deviations_ = std::max(sum_squared_deviations_, 0.0);
    ++replacements_;
    if (replacements_ % capacity_ == 0) {
        recompute();
    }
}
double RollingStats::stddev() const noexcept {
    if (values_.empty()) {
        return 0.0;
    }
    return std::sqrt(sum_squared_deviations_ / static_cast<double>(values_.size()));
}
void RollingStats::recompute() noexcept {
    double total = 0.0;
    for (const double value : values_) {
        total += value;
    }
    mean_ = total / static_cast<double>(values_.size());
    double squares = 0.0;
    for (const double value : values_) {
        squares += (value - mean_) * (value - mean_);
    }
    sum_squared_deviations_ = squares;
}
}  // namespace machinaedge
