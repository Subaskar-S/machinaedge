#pragma once
#include <chrono>
#include <condition_variable>
#include <mutex>
namespace machinaedge {
/// Cooperative shutdown request shared by the worker threads. Sleeping on it wakes at once when
/// stop is requested, so shutdown never waits for a poll interval.
class StopSignal {
  public:
    void request() {
        {
            const std::scoped_lock lock(mutex_);
            requested_ = true;
        }
        changed_.notify_all();
    }
    [[nodiscard]] bool requested() const {
        const std::scoped_lock lock(mutex_);
        return requested_;
    }
    /// Sleep up to `duration`. Returns true when stop was requested (before or during the sleep).
    [[nodiscard]] bool wait_for(std::chrono::milliseconds duration) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, duration, [this] { return requested_; });
    }

  private:
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    bool requested_{false};
};
}  // namespace machinaedge
