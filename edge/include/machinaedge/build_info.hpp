#pragma once

#include <string_view>

namespace machinaedge {

/// Semantic version of the gateway, injected by the build system.
[[nodiscard]] std::string_view version() noexcept;

}  // namespace machinaedge
