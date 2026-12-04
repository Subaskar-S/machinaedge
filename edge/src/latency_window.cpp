#include "machinaedge/latency_window.hpp"

#include <algorithm>
#include <cmath>
namespace machinaedge {
LatencyWindow::LatencyWindow(std::size_t capacity) : capacity_(std::max<std::size_t>(capacity, 1)) {
    values_.reserve(capacity_);
}
void LatencyWindow::add(std::int64_t micros) {
    if (values_.size() < capacity_) {
        values_.push_back(micros);
    } else {
        values_.at(head_) = micros;
        head_ = (head_ + 1) % capacity_;
    }
    ++unreported_;
}
std::int64_t LatencyWindow::percentile(double fraction) const {
    if (values_.empty()) {
        return 0;
    }
    std::vector<std::int64_t> sorted = values_;
    std::sort(sorted.begin(), sorted.end());
    const double clamped = std::clamp(fraction, 0.0, 1.0);
    // Nearest rank: the smallest value with at least `fraction` of the values at or below it.
    const auto rank =
        static_cast<std::size_t>(std::ceil(clamped * static_cast<double>(sorted.size())));
    return sorted.at(std::max<std::size_t>(rank, 1) - 1);
}
std::int64_t LatencyWindow::max() const {
    return values_.empty() ? 0 : *std::max_element(values_.begin(), values_.end());
}
}  // namespace machinaedge
