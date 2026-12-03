#include "machinaedge/diagnosis_engine.hpp"

#include <algorithm>
#include <string>
#include <utility>

#include "number_format.hpp"
namespace machinaedge {
namespace {
std::string_view direction_word(Direction direction) noexcept {
    return direction == Direction::kHigh ? "high" : "low";
}
}  // namespace
DiagnosisEngine::DiagnosisEngine(std::vector<DiagnosisRule> rules) : rules_(std::move(rules)) {}
void DiagnosisEngine::note_activity(Metric metric, Direction direction,
                                    std::chrono::system_clock::time_point at, double value) {
    activity_.insert_or_assign(Key{metric, direction}, Activity{at, value});
}
bool DiagnosisEngine::active(const DiagnosisCondition& condition,
                             std::chrono::system_clock::time_point now,
                             std::chrono::seconds window) const {
    const auto found = activity_.find(Key{condition.metric, condition.direction});
    if (found == activity_.end()) {
        return false;
    }
    // A clock that stepped backwards must not keep old activity alive: use the absolute distance.
    const auto distance = now >= found->second.at ? now - found->second.at : found->second.at - now;
    return distance <= window;
}
std::optional<Diagnosis> DiagnosisEngine::diagnose(std::chrono::system_clock::time_point now,
                                                   Metric metric, Direction direction) const {
    const DiagnosisRule* best = nullptr;
    for (const DiagnosisRule& rule : rules_) {
        // A rule without conditions never involves the trigger, so it can never match.
        const bool involves_trigger =
            std::ranges::any_of(rule.conditions, [&](const DiagnosisCondition& condition) {
                return condition.metric == metric && condition.direction == direction;
            });
        const bool all_active =
            std::ranges::all_of(rule.conditions, [&](const DiagnosisCondition& condition) {
                return active(condition, now, rule.window);
            });
        if (involves_trigger && all_active &&
            (best == nullptr || rule.conditions.size() > best->conditions.size())) {
            best = &rule;
        }
    }
    if (best == nullptr) {
        return std::nullopt;
    }
    Diagnosis diagnosis;
    diagnosis.rule_id = best->id;
    diagnosis.likely_cause = best->likely_cause;
    diagnosis.recommended_inspection = best->recommended_inspection;
    for (const DiagnosisCondition& condition : best->conditions) {
        const Activity& seen = activity_.at(Key{condition.metric, condition.direction});
        diagnosis.evidence.push_back(std::string{metric_name(condition.metric)} + " " +
                                     std::string{direction_word(condition.direction)} + ": " +
                                     format_number(seen.value) + " " +
                                     std::string{canonical_unit(condition.metric)});
    }
    return diagnosis;
}
}  // namespace machinaedge
