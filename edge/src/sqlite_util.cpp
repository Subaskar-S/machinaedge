#include "sqlite_util.hpp"

#include <limits>

namespace machinaedge::sqlite {

StorageError make_error(sqlite3* database, int code, std::string_view context) {
    const char* detail = database != nullptr ? sqlite3_errmsg(database) : sqlite3_errstr(code);
    return StorageError{classify_sqlite_code(code), code,
                        std::string(context) + ": " +
                            (detail != nullptr ? detail : "unknown error")};
}

std::optional<StorageError> exec(sqlite3* database, const std::string& sql) {
    char* message = nullptr;
    const int code = sqlite3_exec(database, sql.c_str(), nullptr, nullptr, &message);
    if (code == SQLITE_OK) {
        return std::nullopt;
    }
    StorageError error{classify_sqlite_code(code), code,
                       message != nullptr ? message : sqlite3_errstr(code)};
    sqlite3_free(message);
    return error;
}

Result<StatementHandle, StorageError> prepare(sqlite3* database, const char* sql) {
    sqlite3_stmt* raw = nullptr;
    const int code = sqlite3_prepare_v2(database, sql, -1, &raw, nullptr);
    StatementHandle statement(raw);
    if (code != SQLITE_OK) {
        return make_error(database, code, std::string("cannot prepare statement: ") + sql);
    }
    return statement;
}

int StatementUse::bind_text(int index, std::string_view text) const noexcept {
    if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return SQLITE_TOOBIG;
    }
    // SQLITE_TRANSIENT makes SQLite copy the bytes; the macro is a function-pointer cast by design.
    return sqlite3_bind_text(statement_, index, text.data(), static_cast<int>(text.size()),
                             SQLITE_TRANSIENT);  // NOLINT(performance-no-int-to-ptr)
}

int StatementUse::bind_texts(std::initializer_list<std::string_view> values) const noexcept {
    int index = 1;
    for (const std::string_view value : values) {
        if (const int code = bind_text(index++, value); code != SQLITE_OK) {
            return code;
        }
    }
    return SQLITE_OK;
}

int StatementUse::bind_int64(int index, std::int64_t value) const noexcept {
    return sqlite3_bind_int64(statement_, index, value);
}

std::string StatementUse::column_text(int index) const {
    const unsigned char* text = sqlite3_column_text(statement_, index);
    if (text == nullptr) {
        return {};
    }
    const auto length = static_cast<std::size_t>(sqlite3_column_bytes(statement_, index));
    // SQLite hands back UTF-8 as unsigned char*; std::string wants char. The cast keeps every byte.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return {reinterpret_cast<const char*>(text), length};
}

}  // namespace machinaedge::sqlite
