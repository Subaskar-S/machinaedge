#include "machinaedge/anomaly.hpp"

namespace machinaedge {

std::string_view to_string(AnomalyKind kind) noexcept {
    switch (kind) {
    case AnomalyKind::kThresholdHigh:
        return "threshold_high";
    case AnomalyKind::kThresholdLow:
        return "threshold_low";
    case AnomalyKind::kStatisticalOutlier:
        return "statistical_outlier";
    case AnomalyKind::kStaleData:
        return "stale_data";
    case AnomalyKind::kCommunicationLoss:
        break;
    }
    return "communication_loss";
}

std::string_view to_string(Severity severity) noexcept {
    switch (severity) {
    case Severity::kWarning:
        return "warning";
    case Severity::kHigh:
        return "high";
    case Severity::kCritical:
        break;
    }
    return "critical";
}

}  // namespace machinaedge
