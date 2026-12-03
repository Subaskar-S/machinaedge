#pragma once

// Helpers shared by the storage tests: deterministic ids, sample and event builders, and a raw
// read-only SQLite connection that inspects the database independently of the code under test.

#include "machinaedge/anomaly.hpp"
#include "machinaedge/id_generator.hpp"
#include "machinaedge/sample.hpp"
#include "machinaedge/storage.hpp"

#include <sqlite3.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "fake_transport.hpp"

namespace machinaedge::testing {

/// "00000000-0000-4000-8000-000000000001", then ...02, and so on. Valid v4 UUIDs, fully
/// predictable.
class SequentialIds final : public IIdGenerator {
  public:
    [[nodiscard]] std::string new_uuid() override {
        const auto number = counter_.fetch_add(1) + 1;
        std::string hex = "0123456789abcdef";
        std::string tail(12, '0');
        for (std::size_t i = 0; i < tail.size(); ++i) {
            tail.at(tail.size() - 1 - i) = hex.at((number >> (4 * i)) & 0xFU);
        }
        return "00000000-0000-4000-8000-" + tail;
    }

  private:
    std::atomic<std::uint64_t> counter_{0};
};

inline Sample make_sample(const std::string& machine_id = "machine-01", double temperature = 65.2,
                          std::chrono::milliseconds offset = std::chrono::milliseconds{0}) {
    Sample sample;
    sample.machine_id = machine_id;
    sample.timestamp =
        std::chrono::system_clock::time_point{std::chrono::milliseconds{1796378400000LL} + offset};
    sample.readings[Metric::kTemperature] = {temperature, Quality::kGood};
    sample.readings[Metric::kVibration] = {2.1, Quality::kGood};
    sample.readings[Metric::kPressure] = {4.5, Quality::kGood};
    sample.readings[Metric::kMotorSpeed] = {1450.0, Quality::kGood};
    return sample;
}

inline AnomalyEvent make_anomaly(const std::string& event_id,
                                 const std::string& machine_id = "machine-01") {
    AnomalyEvent event;
    event.event_id = event_id;
    event.machine_id = machine_id;
    event.timestamp =
        std::chrono::system_clock::time_point{std::chrono::milliseconds{1796378410000LL}};
    event.kind = AnomalyKind::kThresholdHigh;
    event.severity = Severity::kCritical;
    event.metric = Metric::kTemperature;
    event.value = 95.0;
    event.threshold = 85.0;
    event.message = "Temperature 95.0 C exceeds critical limit 85.0 C";
    return event;
}

inline std::string uuid_with_suffix(unsigned number) {
    std::string tail = std::to_string(number);
    tail.insert(0, 12 - tail.size(), '0');
    return "11111111-1111-4111-8111-" + tail;
}

inline StorageOptions default_options() {
    StorageOptions options;
    options.gateway_id = "gateway-01";
    options.busy_timeout = std::chrono::milliseconds{100};
    return options;
}

/// Independent read-only view of a database file (not using Storage).
class RawDatabase {
  public:
    explicit RawDatabase(const std::filesystem::path& path, bool writable = false) {
        const int flags = writable ? SQLITE_OPEN_READWRITE : SQLITE_OPEN_READONLY;
        sqlite3_open_v2(path.string().c_str(), &database_, flags, nullptr);
        sqlite3_busy_timeout(database_, 2000);
    }
    RawDatabase(const RawDatabase&) = delete;
    RawDatabase& operator=(const RawDatabase&) = delete;
    RawDatabase(RawDatabase&&) = delete;
    RawDatabase& operator=(RawDatabase&&) = delete;
    ~RawDatabase() {
        sqlite3_close_v2(database_);
    }

    [[nodiscard]] sqlite3* handle() const {
        return database_;
    }

    /// First column of the first row as an integer, or -1 when the query fails or returns no row.
    [[nodiscard]] std::int64_t integer(const std::string& sql) const {
        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(database_, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK) {
            return -1;
        }
        const std::int64_t value =
            sqlite3_step(statement) == SQLITE_ROW ? sqlite3_column_int64(statement, 0) : -1;
        sqlite3_finalize(statement);
        return value;
    }

    [[nodiscard]] std::string text(const std::string& sql) const {
        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(database_, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK) {
            return "<prepare failed>";
        }
        std::string value = "<no row>";
        if (sqlite3_step(statement) == SQLITE_ROW) {
            const unsigned char* column = sqlite3_column_text(statement, 0);
            value = column != nullptr ? reinterpret_cast<const char*>(column) : "<null>";  // NOLINT
        }
        sqlite3_finalize(statement);
        return value;
    }

    /// Execute SQL that changes data. Returns the SQLite result code.
    [[nodiscard]] int exec(const std::string& sql) const {
        return sqlite3_exec(database_, sql.c_str(), nullptr, nullptr, nullptr);
    }

  private:
    sqlite3* database_{nullptr};
};

struct OpenedStorage {
    std::unique_ptr<Storage> storage;
    StorageError error;
};

}  // namespace machinaedge::testing
