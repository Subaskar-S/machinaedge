#include "machinaedge/storage_schema.hpp"

#include <array>
#include <string>

#include "sqlite_util.hpp"

namespace machinaedge {
namespace {

// Table layout is documented in .kiro/specs/machinaedge-platform/design.md. STRICT tables make
// SQLite reject values of the wrong type instead of silently storing them.
constexpr std::string_view kInitialSchema = R"sql(
CREATE TABLE telemetry (
    id           INTEGER PRIMARY KEY,
    message_id   TEXT NOT NULL UNIQUE,
    gateway_id   TEXT NOT NULL,
    machine_id   TEXT NOT NULL,
    sequence     INTEGER NOT NULL CHECK (sequence >= 0),
    ts_utc       TEXT NOT NULL,
    payload_json TEXT NOT NULL,
    UNIQUE (gateway_id, machine_id, sequence)
) STRICT;
CREATE INDEX idx_telemetry_machine_ts ON telemetry (machine_id, ts_utc);

CREATE TABLE anomalies (
    id           INTEGER PRIMARY KEY,
    event_id     TEXT NOT NULL UNIQUE,
    machine_id   TEXT NOT NULL,
    ts_utc       TEXT NOT NULL,
    severity     TEXT NOT NULL CHECK (severity IN ('warning', 'high', 'critical')),
    payload_json TEXT NOT NULL
) STRICT;
CREATE INDEX idx_anomalies_machine_ts ON anomalies (machine_id, ts_utc);

CREATE TABLE outbox (
    id           INTEGER PRIMARY KEY,
    message_id   TEXT NOT NULL UNIQUE,
    topic        TEXT NOT NULL,
    payload_json TEXT NOT NULL,
    created_utc  TEXT NOT NULL,
    sent_utc     TEXT
) STRICT;
CREATE INDEX idx_outbox_pending ON outbox (id) WHERE sent_utc IS NULL;
)sql";

constexpr std::array<Migration, 1> kMigrations{{
    {1, "initial schema: telemetry, anomalies, outbox", kInitialSchema},
}};

constexpr std::string_view kBootstrapSql =
    "CREATE TABLE IF NOT EXISTS schema_migrations ("
    "version INTEGER PRIMARY KEY, name TEXT NOT NULL, applied_utc TEXT NOT NULL) STRICT";

std::optional<StorageError> check_migration_list(std::span<const Migration> migrations) {
    int expected = 1;
    for (const Migration& migration : migrations) {
        if (migration.version != expected) {
            return StorageError{StorageErrorKind::kSchema, 0,
                                "migration versions must be 1, 2, 3, ... without gaps; found " +
                                    std::to_string(migration.version) + " where " +
                                    std::to_string(expected) + " was expected"};
        }
        ++expected;
    }
    return std::nullopt;
}

std::optional<StorageError> apply_one(sqlite3* database, const Migration& migration,
                                      std::string_view applied_at_utc) {
    if (auto error = sqlite::exec(database, "BEGIN IMMEDIATE")) {
        return error;
    }
    const auto fail = [&](StorageError error) {
        (void)sqlite::exec(database, "ROLLBACK");
        error.kind = StorageErrorKind::kSchema;
        error.message = "migration " + std::to_string(migration.version) + " (" +
                        std::string(migration.name) +
                        ") failed and was rolled back: " + error.message;
        return std::optional<StorageError>(std::move(error));
    };
    if (auto error = sqlite::exec(database, std::string(migration.sql))) {
        return fail(std::move(*error));
    }
    auto insert = sqlite::prepare(
        database, "INSERT INTO schema_migrations (version, name, applied_utc) VALUES (?1, ?2, ?3)");
    if (!insert.ok()) {
        return fail(insert.error());
    }
    const sqlite::StatementHandle statement = std::move(insert).take_value();
    const sqlite::StatementUse use(statement.get());
    int code = use.bind_int64(1, migration.version);
    if (code == SQLITE_OK) {
        code = use.bind_text(2, migration.name);
    }
    if (code == SQLITE_OK) {
        code = use.bind_text(3, applied_at_utc);
    }
    if (code != SQLITE_OK) {
        return fail(sqlite::make_error(database, code, "cannot bind migration row"));
    }
    if (code = use.step(); code != SQLITE_DONE) {
        return fail(sqlite::make_error(database, code, "cannot record migration"));
    }
    if (auto error = sqlite::exec(database, "COMMIT")) {
        return fail(std::move(*error));
    }
    return std::nullopt;
}

}  // namespace

std::string_view to_string(StorageErrorKind kind) noexcept {
    switch (kind) {
    case StorageErrorKind::kOpen:
        return "open";
    case StorageErrorKind::kBusy:
        return "busy";
    case StorageErrorKind::kFull:
        return "full";
    case StorageErrorKind::kIo:
        return "io";
    case StorageErrorKind::kCorrupt:
        return "corrupt";
    case StorageErrorKind::kSchema:
        return "schema";
    case StorageErrorKind::kConstraint:
        return "constraint";
    case StorageErrorKind::kInvalidArgument:
        break;
    }
    return "invalid_argument";
}

StorageErrorKind classify_sqlite_code(int code) noexcept {
    constexpr int kPrimaryCodeMask = 0xFF;  // the low byte is the primary result code
    switch (code & kPrimaryCodeMask) {
    case SQLITE_BUSY:
    case SQLITE_LOCKED:
        return StorageErrorKind::kBusy;
    case SQLITE_FULL:
        return StorageErrorKind::kFull;
    case SQLITE_CONSTRAINT:
        return StorageErrorKind::kConstraint;
    case SQLITE_CORRUPT:
    case SQLITE_NOTADB:
        return StorageErrorKind::kCorrupt;
    case SQLITE_CANTOPEN:
        return StorageErrorKind::kOpen;
    default:
        return StorageErrorKind::kIo;
    }
}

std::span<const Migration> builtin_migrations() noexcept {
    return kMigrations;
}

int latest_schema_version() noexcept {
    return kMigrations.back().version;
}

Result<int, StorageError> current_schema_version(sqlite3* database) {
    auto probe = sqlite::prepare(
        database,
        "SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'schema_migrations'");
    if (!probe.ok()) {
        return probe.error();
    }
    {
        const sqlite::StatementHandle statement = std::move(probe).take_value();
        const sqlite::StatementUse use(statement.get());
        const int code = use.step();
        if (code == SQLITE_DONE) {
            return 0;  // no migrations table yet: empty database
        }
        if (code != SQLITE_ROW) {
            return sqlite::make_error(database, code, "cannot inspect database");
        }
    }
    auto query =
        sqlite::prepare(database, "SELECT COALESCE(MAX(version), 0) FROM schema_migrations");
    if (!query.ok()) {
        return query.error();
    }
    const sqlite::StatementHandle statement = std::move(query).take_value();
    const sqlite::StatementUse use(statement.get());
    if (const int code = use.step(); code != SQLITE_ROW) {
        return sqlite::make_error(database, code, "cannot read schema version");
    }
    return static_cast<int>(use.column_int64(0));
}

std::optional<StorageError> apply_migrations(sqlite3* database,
                                             std::span<const Migration> migrations,
                                             std::string_view applied_at_utc) {
    if (auto error = check_migration_list(migrations)) {
        return error;
    }
    if (auto error = sqlite::exec(database, std::string(kBootstrapSql))) {
        error->kind = StorageErrorKind::kSchema;
        return error;
    }
    const auto current = current_schema_version(database);
    if (!current.ok()) {
        return current.error();
    }
    const int latest = migrations.empty() ? 0 : migrations.back().version;
    if (current.value() > latest) {
        return StorageError{StorageErrorKind::kSchema, 0,
                            "database schema version " + std::to_string(current.value()) +
                                " is newer than this gateway supports (" + std::to_string(latest) +
                                "); refusing to open it"};
    }
    for (const Migration& migration : migrations) {
        if (migration.version > current.value()) {
            if (auto error = apply_one(database, migration, applied_at_utc)) {
                return error;
            }
        }
    }
    return std::nullopt;
}

}  // namespace machinaedge
