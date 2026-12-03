#pragma once

// Internal helpers for the SQLite C API: RAII handles and error translation. Not a public header.

#include "machinaedge/result.hpp"
#include "machinaedge/storage_schema.hpp"

#include <sqlite3.h>

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace machinaedge::sqlite {

struct DatabaseCloser {
    void operator()(sqlite3* database) const noexcept {
        sqlite3_close_v2(database);
    }
};
using DatabaseHandle = std::unique_ptr<sqlite3, DatabaseCloser>;

struct StatementFinalizer {
    void operator()(sqlite3_stmt* statement) const noexcept {
        sqlite3_finalize(statement);
    }
};
using StatementHandle = std::unique_ptr<sqlite3_stmt, StatementFinalizer>;

/// Build a StorageError from an SQLite result code and the database's current message.
[[nodiscard]] StorageError make_error(sqlite3* database, int code, std::string_view context);

/// Run SQL that returns no rows (may contain several statements).
[[nodiscard]] std::optional<StorageError> exec(sqlite3* database, const std::string& sql);

[[nodiscard]] Result<StatementHandle, StorageError> prepare(sqlite3* database, const char* sql);

/// Resets a prepared statement and clears its bindings when it goes out of scope, so a statement
/// can never keep a lock or stale parameters after an early return.
class StatementUse {
  public:
    explicit StatementUse(sqlite3_stmt* statement) noexcept : statement_(statement) {}
    StatementUse(const StatementUse&) = delete;
    StatementUse& operator=(const StatementUse&) = delete;
    StatementUse(StatementUse&&) = delete;
    StatementUse& operator=(StatementUse&&) = delete;
    ~StatementUse() {
        sqlite3_reset(statement_);
        sqlite3_clear_bindings(statement_);
    }

    [[nodiscard]] sqlite3_stmt* get() const noexcept {
        return statement_;
    }

    [[nodiscard]] int bind_text(int index, std::string_view text) const noexcept;
    [[nodiscard]] int bind_int64(int index, std::int64_t value) const noexcept;

    /// Bind a fixed list of text parameters (indexes 1, 2, ...). Returns the first failing SQLite
    /// code.
    [[nodiscard]] int bind_texts(std::initializer_list<std::string_view> values) const noexcept;
    [[nodiscard]] int step() const noexcept {
        return sqlite3_step(statement_);
    }

    [[nodiscard]] std::string column_text(int index) const;
    [[nodiscard]] std::int64_t column_int64(int index) const noexcept {
        return sqlite3_column_int64(statement_, index);
    }

  private:
    sqlite3_stmt* statement_;
};

}  // namespace machinaedge::sqlite
