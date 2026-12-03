#pragma once

#include <string_view>

namespace machinaedge {

/// Format checks that mirror the patterns in contracts/schemas/common.v1.schema.json.

/// ^[a-z0-9][a-z0-9-]{1,62}$  (machine_id, gateway_id)
[[nodiscard]] bool is_identifier(std::string_view text);

/// ^[a-z][a-z0-9_]{1,63}$  (rule ids, error codes)
[[nodiscard]] bool is_snake_id(std::string_view text);

/// Lowercase RFC 4122 text form, 8-4-4-4-12 hexadecimal digits.
[[nodiscard]] bool is_uuid(std::string_view text);

/// YYYY-MM-DDTHH:MM:SS[.f{1,6}]Z. UTC only, offsets are rejected.
[[nodiscard]] bool is_utc_timestamp(std::string_view text);

}  // namespace machinaedge
