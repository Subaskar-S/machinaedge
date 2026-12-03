#pragma once
// Private helper: fixed-point numbers for human readable messages (not for wire values).
#include <iomanip>
#include <sstream>
#include <string>
namespace machinaedge {
inline constexpr int kMessageDecimals = 2;
[[nodiscard]] inline std::string format_number(double value, int decimals = kMessageDecimals) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(decimals) << value;
    return out.str();
}
}  // namespace machinaedge
