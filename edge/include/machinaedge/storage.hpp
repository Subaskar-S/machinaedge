#pragma once

#include "machinaedge/anomaly.hpp"
#include "machinaedge/clock.hpp"
#include "machinaedge/id_generator.hpp"
#include "machinaedge/result.hpp"
#include "machinaedge/sample.hpp"
#include "machinaedge/storage_schema.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace machinaedge {

inline constexpr std::chrono::milliseconds kDefaultBusyTimeout{2000};

struct StorageOptions {
    std::string gateway_id;
    std::string topic_prefix{"machinaedge"};
    /// Longest time to wait for another connection's lock before reporting kBusy.
    std::chrono::milliseconds busy_timeout{kDefaultBusyTimeout};
    /// Upper bound on the database file size in bytes (0 = unlimited). Protects small edge disks;
    /// writes beyond it fail with kFull instead of filling the disk.
    std::uint64_t max_database_bytes{0};
};

/// ok: last write succeeded. degraded: transient failure (database locked). failed: the database
/// cannot be written (disk full, I/O error, corruption). Matches connectivity-status.v1
/// storage.state.
enum class StorageState : std::uint8_t { kOk, kDegraded, kFailed };

[[nodiscard]] std::string_view to_string(StorageState state) noexcept;

struct StorageStatus {
    StorageState state{StorageState::kOk};
    std::uint64_t telemetry_rows{0};
    std::uint64_t pending_outbox{0};
    /// Samples that could not be stored. Their sequence numbers are consumed, so the gap is
    /// visible.
    std::uint64_t dropped_samples{0};
    std::optional<StorageError> last_error;
};

struct CommitInfo {
    std::uint64_t sequence{0};
    std::string message_id;
};

/// A message waiting for broker acknowledgement.
struct OutboxRecord {
    std::int64_t id{0};
    std::string message_id;
    std::string topic;
    std::string payload_json;
};

/// The gateway's local database. The gateway is its only writer (see docs/architecture.md); other
/// services open the file read-only. Safe to use from several threads: every call is serialised.
class Storage {
  public:
    /// Open or create the database, enable WAL, apply migrations and recover sequence numbers.
    [[nodiscard]] static Result<std::unique_ptr<Storage>, StorageError>
    open(const std::filesystem::path& path, StorageOptions options, const IClock& clock,
         IIdGenerator& ids);

    ~Storage();
    Storage(const Storage&) = delete;
    Storage& operator=(const Storage&) = delete;
    Storage(Storage&&) = delete;
    Storage& operator=(Storage&&) = delete;

    /// Store one sample, its anomalies and the matching outbox rows in a single transaction.
    /// All or nothing: on any error nothing is written. The sequence number is consumed either way,
    /// so a lost sample leaves a visible gap.
    [[nodiscard]] Result<CommitInfo, StorageError> commit(const Sample& sample,
                                                          std::span<const AnomalyEvent> anomalies);

    /// Store anomaly events that belong to no sample (stale data, communication loss) and their
    /// outbox rows in one transaction. All or nothing. Storage health is updated like for
    /// `commit`, but `dropped_samples` is not, because no sample was lost.
    [[nodiscard]] std::optional<StorageError> commit_events(std::span<const AnomalyEvent> events);
    /// Unsent outbox rows, oldest first.
    [[nodiscard]] Result<std::vector<OutboxRecord>, StorageError> pending_outbox(std::size_t limit);

    /// Mark a row as acknowledged by the broker. Idempotent.
    [[nodiscard]] std::optional<StorageError> mark_sent(std::int64_t outbox_id);

    /// Delete acknowledged outbox rows older than `cutoff`. Returns how many were removed.
    [[nodiscard]] Result<std::uint64_t, StorageError>
    prune_sent_outbox(std::chrono::system_clock::time_point cutoff);

    /// The sequence number the next sample of this machine will receive.
    [[nodiscard]] std::uint64_t next_sequence(const std::string& machine_id);

    [[nodiscard]] StorageStatus status();

  private:
    struct Impl;
    struct PassKey {
        explicit PassKey() = default;
    };

  public:
    Storage(PassKey, std::unique_ptr<Impl> impl);

  private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace machinaedge
