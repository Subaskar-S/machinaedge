#pragma once

#include "machinaedge/result.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

struct sqlite3;

namespace machinaedge {

enum class StorageErrorKind : std::uint8_t {
    kOpen,            ///< The database file cannot be opened or configured.
    kBusy,            ///< Another connection holds a lock; transient.
    kFull,            ///< Disk or configured size limit reached.
    kIo,              ///< Disk I/O or permission failure.
    kCorrupt,         ///< The file is damaged or is not a database.
    kSchema,          ///< Unknown or newer schema version, or a failed migration.
    kConstraint,      ///< A uniqueness or type rule was violated (a logic error in the caller).
    kInvalidArgument  ///< The data to store violates the message contracts.
};

struct StorageError {
    StorageErrorKind kind{StorageErrorKind::kIo};
    int sqlite_code{0};  ///< Extended SQLite result code, 0 when not from SQLite.
    std::string message;
};

[[nodiscard]] std::string_view to_string(StorageErrorKind kind) noexcept;

/// Map an SQLite result code to an error kind.
[[nodiscard]] StorageErrorKind classify_sqlite_code(int code) noexcept;

/// One forward-only schema change. Versions are 1, 2, 3, ... without gaps.
struct Migration {
    int version;
    std::string_view name;
    std::string_view sql;
};

/// The migrations shipped with this gateway version.
[[nodiscard]] std::span<const Migration> builtin_migrations() noexcept;

/// Highest version in the shipped migrations.
[[nodiscard]] int latest_schema_version() noexcept;

/// Apply every migration newer than the database's current version, each in its own transaction
/// together with its schema_migrations row. A failing migration is rolled back completely and
/// reported. Returns an error if the database is newer than `migrations` (a downgrade is refused).
[[nodiscard]] std::optional<StorageError> apply_migrations(sqlite3* database,
                                                           std::span<const Migration> migrations,
                                                           std::string_view applied_at_utc);

/// Current schema version recorded in the database (0 for an empty database).
[[nodiscard]] Result<int, StorageError> current_schema_version(sqlite3* database);

}  // namespace machinaedge
