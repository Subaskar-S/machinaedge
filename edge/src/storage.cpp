#include "machinaedge/storage.hpp"

#include "machinaedge/messages.hpp"
#include "machinaedge/text_checks.hpp"
#include "machinaedge/time_format.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <mutex>
#include <utility>

#include "sqlite_util.hpp"

namespace machinaedge {
namespace {

constexpr std::uint64_t kMaxSequence =
    static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());

bool is_valid_topic_prefix(const std::string& prefix) {
    if (prefix.empty() || prefix.front() == '/' || prefix.back() == '/') {
        return false;
    }
    return std::ranges::all_of(prefix, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '/';
    });
}

StorageError invalid_argument(std::string message) {
    return StorageError{StorageErrorKind::kInvalidArgument, 0, std::move(message)};
}

}  // namespace

std::string_view to_string(StorageState state) noexcept {
    switch (state) {
    case StorageState::kOk:
        return "ok";
    case StorageState::kDegraded:
        return "degraded";
    case StorageState::kFailed:
        break;
    }
    return "failed";
}

struct Storage::Impl {
    Impl(StorageOptions storage_options, const IClock& clock_source, IIdGenerator& id_source)
        : options(std::move(storage_options)), clock(&clock_source), ids(&id_source) {}

    std::mutex mutex;
    sqlite::DatabaseHandle database;
    StorageOptions options;
    const IClock* clock;
    IIdGenerator* ids;

    sqlite::StatementHandle insert_telemetry;
    sqlite::StatementHandle insert_anomaly;
    sqlite::StatementHandle insert_outbox;
    sqlite::StatementHandle select_pending;
    sqlite::StatementHandle update_sent;
    sqlite::StatementHandle delete_sent;
    sqlite::StatementHandle count_pending;
    sqlite::StatementHandle count_telemetry;

    std::map<std::string, std::uint64_t> sequences;  // machine_id -> next sequence
    StorageState state{StorageState::kOk};
    std::uint64_t dropped_samples{0};
    std::optional<StorageError> last_error;

    [[nodiscard]] std::string telemetry_topic(const std::string& machine_id) const {
        return options.topic_prefix + "/" + machine_id + "/telemetry";
    }
    [[nodiscard]] std::string anomaly_topic(const std::string& machine_id) const {
        return options.topic_prefix + "/" + machine_id + "/anomaly";
    }

    [[nodiscard]] std::optional<StorageError> configure() const;
    [[nodiscard]] std::optional<StorageError> prepare_statements();
    [[nodiscard]] std::optional<StorageError> recover_sequences();
    [[nodiscard]] std::uint64_t take_sequence(const std::string& machine_id);

    struct Prepared {
        std::string telemetry_payload;
        std::vector<std::pair<const AnomalyEvent*, std::string>> anomaly_payloads;
    };
    [[nodiscard]] Result<Prepared, StorageError>
    prepare_payloads(const TelemetryEnvelope& envelope, const Sample& sample,
                     std::span<const AnomalyEvent> anomalies) const;

    [[nodiscard]] std::optional<StorageError>
    insert_outbox_row(const std::string& message_id, const std::string& topic,
                      const std::string& payload, const std::string& created_utc) const;
    [[nodiscard]] std::optional<StorageError>
    insert_telemetry_row(const TelemetryEnvelope& envelope, const Sample& sample,
                         const std::string& payload) const;
    [[nodiscard]] std::optional<StorageError> insert_anomaly_row(const AnomalyEvent& event,
                                                                 const std::string& payload) const;
    [[nodiscard]] std::optional<StorageError> write_all(const TelemetryEnvelope& envelope,
                                                        const Sample& sample,
                                                        const Prepared& prepared) const;
    void record_failure(const StorageError& error, bool lost_sample = true);
    void record_success();
    [[nodiscard]] Result<std::uint64_t, StorageError>
    count(const sqlite::StatementHandle& statement) const;
};

std::optional<StorageError> Storage::Impl::configure() const {
    sqlite3* db = database.get();
    sqlite3_extended_result_codes(db, 1);
    sqlite3_busy_timeout(db, static_cast<int>(options.busy_timeout.count()));

    {
        auto probe = sqlite::prepare(db, "PRAGMA journal_mode = WAL");
        if (!probe.ok()) {
            return probe.error();
        }
        const sqlite::StatementHandle statement = std::move(probe).take_value();
        const sqlite::StatementUse use(statement.get());
        if (use.step() != SQLITE_ROW) {
            return sqlite::make_error(db, sqlite3_errcode(db), "cannot enable WAL mode");
        }
        const std::string mode = use.column_text(0);
        // An in-memory database (used by tests) reports "memory"; any other answer means the file
        // system cannot do WAL and readers could block the writer.
        if (mode != "wal" && mode != "memory") {
            return StorageError{StorageErrorKind::kOpen, 0,
                                "WAL journal mode unavailable (got \"" + mode + "\")"};
        }
    }
    // FULL keeps every acknowledged commit durable across power loss. Telemetry arrives at about 1
    // Hz, so the extra fsync is affordable; the benchmark (make bench) records the cost.
    if (auto error = sqlite::exec(db, "PRAGMA synchronous = FULL")) {
        return error;
    }
    if (options.max_database_bytes > 0) {
        auto size = sqlite::prepare(db, "PRAGMA page_size");
        if (!size.ok()) {
            return size.error();
        }
        const sqlite::StatementHandle statement = std::move(size).take_value();
        const sqlite::StatementUse use(statement.get());
        if (use.step() != SQLITE_ROW) {
            return sqlite::make_error(db, sqlite3_errcode(db), "cannot read page size");
        }
        const auto page_size = static_cast<std::uint64_t>(use.column_int64(0));
        const std::uint64_t pages =
            std::max<std::uint64_t>(options.max_database_bytes / page_size, 1);
        if (auto error = sqlite::exec(db, "PRAGMA max_page_count = " + std::to_string(pages))) {
            return error;
        }
    }
    return std::nullopt;
}

std::optional<StorageError> Storage::Impl::prepare_statements() {
    sqlite3* db = database.get();
    struct Entry {
        sqlite::StatementHandle* target;
        const char* sql;
    };
    const std::array<Entry, 8> entries{{
        {&insert_telemetry, "INSERT INTO telemetry (message_id, gateway_id, machine_id, sequence, "
                            "ts_utc, payload_json) "
                            "VALUES (?1, ?2, ?3, ?4, ?5, ?6)"},
        {&insert_anomaly, "INSERT INTO anomalies (event_id, machine_id, ts_utc, severity, "
                          "payload_json) VALUES (?1, ?2, ?3, ?4, ?5)"},
        {&insert_outbox, "INSERT INTO outbox (message_id, topic, payload_json, created_utc) VALUES "
                         "(?1, ?2, ?3, ?4)"},
        {&select_pending, "SELECT id, message_id, topic, payload_json FROM outbox WHERE sent_utc "
                          "IS NULL ORDER BY id LIMIT ?1"},
        {&update_sent, "UPDATE outbox SET sent_utc = ?1 WHERE id = ?2 AND sent_utc IS NULL"},
        {&delete_sent, "DELETE FROM outbox WHERE sent_utc IS NOT NULL AND sent_utc < ?1"},
        {&count_pending, "SELECT COUNT(*) FROM outbox WHERE sent_utc IS NULL"},
        {&count_telemetry, "SELECT COUNT(*) FROM telemetry"},
    }};
    for (const Entry& entry : entries) {
        auto prepared = sqlite::prepare(db, entry.sql);
        if (!prepared.ok()) {
            return prepared.error();
        }
        *entry.target = std::move(prepared).take_value();
    }
    return std::nullopt;
}

std::optional<StorageError> Storage::Impl::recover_sequences() {
    auto query = sqlite::prepare(database.get(), "SELECT machine_id, MAX(sequence) FROM telemetry "
                                                 "WHERE gateway_id = ?1 GROUP BY machine_id");
    if (!query.ok()) {
        return query.error();
    }
    const sqlite::StatementHandle statement = std::move(query).take_value();
    const sqlite::StatementUse use(statement.get());
    if (const int bound = use.bind_text(1, options.gateway_id); bound != SQLITE_OK) {
        return sqlite::make_error(database.get(), bound, "cannot bind gateway id");
    }
    int code = use.step();
    while (code == SQLITE_ROW) {
        // The next sequence is one above the highest stored one, so a restart never reuses a
        // number.
        sequences[use.column_text(0)] = static_cast<std::uint64_t>(use.column_int64(1)) + 1;
        code = use.step();
    }
    if (code != SQLITE_DONE) {
        return sqlite::make_error(database.get(), code, "cannot recover sequence numbers");
    }
    return std::nullopt;
}

std::uint64_t Storage::Impl::take_sequence(const std::string& machine_id) {
    std::uint64_t& next =
        sequences[machine_id];  // starts at 0 for a machine seen for the first time
    return next++;
}

Result<Storage::Impl::Prepared, StorageError>
Storage::Impl::prepare_payloads(const TelemetryEnvelope& envelope, const Sample& sample,
                                std::span<const AnomalyEvent> anomalies) const {
    Prepared prepared;
    if (envelope.sequence > kMaxSequence) {
        return invalid_argument("sequence number exhausted");
    }
    Serialised telemetry = serialize_telemetry(envelope, sample);
    if (!telemetry.ok()) {
        return invalid_argument("telemetry: " + telemetry.error().message);
    }
    prepared.telemetry_payload = std::move(telemetry).take_value();
    for (const AnomalyEvent& event : anomalies) {
        if (event.machine_id != sample.machine_id) {
            return invalid_argument("anomaly " + event.event_id + " belongs to another machine");
        }
        Serialised payload = serialize_anomaly(options.gateway_id, event);
        if (!payload.ok()) {
            return invalid_argument("anomaly: " + payload.error().message);
        }
        prepared.anomaly_payloads.emplace_back(&event, std::move(payload).take_value());
    }
    return prepared;
}

std::optional<StorageError> Storage::Impl::insert_outbox_row(const std::string& message_id,
                                                             const std::string& topic,
                                                             const std::string& payload,
                                                             const std::string& created_utc) const {
    const sqlite::StatementUse use(insert_outbox.get());
    if (const int code = use.bind_texts({message_id, topic, payload, created_utc});
        code != SQLITE_OK) {
        return sqlite::make_error(database.get(), code, "cannot bind outbox row");
    }
    if (const int code = use.step(); code != SQLITE_DONE) {
        return sqlite::make_error(database.get(), code, "cannot insert outbox row");
    }
    return std::nullopt;
}

std::optional<StorageError> Storage::Impl::insert_telemetry_row(const TelemetryEnvelope& envelope,
                                                                const Sample& sample,
                                                                const std::string& payload) const {
    const sqlite::StatementUse use(insert_telemetry.get());
    constexpr int kSequenceColumn = 4;
    constexpr int kTimestampColumn = 5;
    constexpr int kPayloadColumn = 6;
    int code = use.bind_texts({envelope.message_id, envelope.gateway_id, sample.machine_id});
    if (code == SQLITE_OK) {
        code = use.bind_int64(kSequenceColumn, static_cast<std::int64_t>(envelope.sequence));
    }
    if (code == SQLITE_OK) {
        code = use.bind_text(kTimestampColumn, format_utc_timestamp(sample.timestamp));
    }
    if (code == SQLITE_OK) {
        code = use.bind_text(kPayloadColumn, payload);
    }
    if (code != SQLITE_OK) {
        return sqlite::make_error(database.get(), code, "cannot bind telemetry row");
    }
    if (code = use.step(); code != SQLITE_DONE) {
        return sqlite::make_error(database.get(), code, "cannot insert telemetry row");
    }
    return std::nullopt;
}

std::optional<StorageError> Storage::Impl::insert_anomaly_row(const AnomalyEvent& event,
                                                              const std::string& payload) const {
    const sqlite::StatementUse use(insert_anomaly.get());
    if (const int code =
            use.bind_texts({event.event_id, event.machine_id, format_utc_timestamp(event.timestamp),
                            to_string(event.severity), payload});
        code != SQLITE_OK) {
        return sqlite::make_error(database.get(), code, "cannot bind anomaly row");
    }
    if (const int code = use.step(); code != SQLITE_DONE) {
        return sqlite::make_error(database.get(), code, "cannot insert anomaly row");
    }
    return std::nullopt;
}

std::optional<StorageError> Storage::Impl::write_all(const TelemetryEnvelope& envelope,
                                                     const Sample& sample,
                                                     const Prepared& prepared) const {
    const std::string created = format_utc_timestamp(clock->now());
    if (auto error = insert_telemetry_row(envelope, sample, prepared.telemetry_payload)) {
        return error;
    }
    if (auto error = insert_outbox_row(envelope.message_id, telemetry_topic(sample.machine_id),
                                       prepared.telemetry_payload, created)) {
        return error;
    }
    for (const auto& [event, payload] : prepared.anomaly_payloads) {
        if (auto error = insert_anomaly_row(*event, payload)) {
            return error;
        }
        if (auto error = insert_outbox_row(event->event_id, anomaly_topic(event->machine_id),
                                           payload, created)) {
            return error;
        }
    }
    return std::nullopt;
}

void Storage::Impl::record_failure(const StorageError& error, bool lost_sample) {
    if (lost_sample) {
        ++dropped_samples;
    }
    last_error = error;
    switch (error.kind) {
    case StorageErrorKind::kBusy:
        state = StorageState::kDegraded;
        break;
    case StorageErrorKind::kFull:
    case StorageErrorKind::kIo:
    case StorageErrorKind::kCorrupt:
    case StorageErrorKind::kOpen:
        state = StorageState::kFailed;
        break;
    case StorageErrorKind::kSchema:
    case StorageErrorKind::kConstraint:
    case StorageErrorKind::kInvalidArgument:
        break;  // a caller error says nothing about the health of the database
    }
}

void Storage::Impl::record_success() {
    state = StorageState::kOk;
    last_error.reset();
}

Result<std::uint64_t, StorageError>
Storage::Impl::count(const sqlite::StatementHandle& statement) const {
    const sqlite::StatementUse use(statement.get());
    if (const int code = use.step(); code != SQLITE_ROW) {
        return sqlite::make_error(database.get(), code, "cannot count rows");
    }
    return static_cast<std::uint64_t>(use.column_int64(0));
}

// ------------------------------------------------------------------ Storage

Storage::Storage(PassKey /*key*/, std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Storage::~Storage() = default;

Result<std::unique_ptr<Storage>, StorageError> Storage::open(const std::filesystem::path& path,
                                                             StorageOptions options,
                                                             const IClock& clock,
                                                             IIdGenerator& ids) {
    if (!is_identifier(options.gateway_id)) {
        return invalid_argument("gateway_id must match ^[a-z0-9][a-z0-9-]{1,62}$");
    }
    if (!is_valid_topic_prefix(options.topic_prefix)) {
        return invalid_argument("topic prefix may only contain a-z, 0-9, '-', '_' and inner '/'");
    }
    auto impl = std::make_unique<Impl>(std::move(options), clock, ids);

    sqlite3* raw = nullptr;
    const int code = sqlite3_open_v2(
        path.string().c_str(), &raw,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    impl->database.reset(raw);
    if (code != SQLITE_OK) {
        return sqlite::make_error(raw, code, "cannot open database " + path.string());
    }
    if (auto error = impl->configure()) {
        return *error;
    }
    if (auto error =
            apply_migrations(raw, builtin_migrations(), format_utc_timestamp(clock.now()))) {
        return *error;
    }
    if (auto error = impl->prepare_statements()) {
        return *error;
    }
    if (auto error = impl->recover_sequences()) {
        return *error;
    }
    return std::make_unique<Storage>(PassKey{}, std::move(impl));
}

Result<CommitInfo, StorageError> Storage::commit(const Sample& sample,
                                                 std::span<const AnomalyEvent> anomalies) {
    const std::scoped_lock lock(impl_->mutex);
    Impl& impl = *impl_;

    // The sequence is consumed before anything can fail, so a lost sample leaves a gap that readers
    // can see.
    TelemetryEnvelope envelope{impl.ids->new_uuid(), impl.options.gateway_id,
                               impl.take_sequence(sample.machine_id)};

    const auto fail = [&impl](StorageError error) {
        impl.record_failure(error);
        return Result<CommitInfo, StorageError>(std::move(error));
    };
    auto prepared = impl.prepare_payloads(envelope, sample, anomalies);
    if (!prepared.ok()) {
        return fail(prepared.error());
    }
    sqlite3* db = impl.database.get();
    if (auto error = sqlite::exec(db, "BEGIN IMMEDIATE")) {
        return fail(std::move(*error));
    }
    std::optional<StorageError> error = impl.write_all(envelope, sample, prepared.value());
    if (!error) {
        error = sqlite::exec(db, "COMMIT");
    }
    if (error) {
        (void)sqlite::exec(
            db, "ROLLBACK");  // may fail if SQLite already rolled back; nothing more to do
        return fail(std::move(*error));
    }
    impl.record_success();
    return CommitInfo{envelope.sequence, envelope.message_id};
}

std::optional<StorageError> Storage::commit_events(std::span<const AnomalyEvent> events) {
    if (events.empty()) {
        return std::nullopt;
    }
    const std::scoped_lock lock(impl_->mutex);
    Impl& impl = *impl_;
    const auto fail = [&impl](StorageError error) {
        impl.record_failure(error, false);
        return std::optional<StorageError>(std::move(error));
    };
    std::vector<std::pair<const AnomalyEvent*, std::string>> payloads;
    for (const AnomalyEvent& event : events) {
        Serialised payload = serialize_anomaly(impl.options.gateway_id, event);
        if (!payload.ok()) {
            return fail(invalid_argument("anomaly: " + payload.error().message));
        }
        payloads.emplace_back(&event, std::move(payload).take_value());
    }
    sqlite3* db = impl.database.get();
    if (auto error = sqlite::exec(db, "BEGIN IMMEDIATE")) {
        return fail(std::move(*error));
    }
    const std::string created = format_utc_timestamp(impl.clock->now());
    std::optional<StorageError> error;
    for (const auto& [event, payload] : payloads) {
        error = impl.insert_anomaly_row(*event, payload);
        if (!error) {
            error = impl.insert_outbox_row(event->event_id, impl.anomaly_topic(event->machine_id),
                                           payload, created);
        }
        if (error) {
            break;
        }
    }
    if (!error) {
        error = sqlite::exec(db, "COMMIT");
    }
    if (error) {
        (void)sqlite::exec(db, "ROLLBACK");
        return fail(std::move(*error));
    }
    impl.record_success();
    return std::nullopt;
}
Result<std::vector<OutboxRecord>, StorageError> Storage::pending_outbox(std::size_t limit) {
    const std::scoped_lock lock(impl_->mutex);
    const sqlite::StatementUse use(impl_->select_pending.get());
    if (const int bound = use.bind_int64(
            1, static_cast<std::int64_t>(std::min<std::size_t>(limit, kMaxSequence)));
        bound != SQLITE_OK) {
        return sqlite::make_error(impl_->database.get(), bound, "cannot bind outbox limit");
    }
    std::vector<OutboxRecord> records;
    int code = use.step();
    while (code == SQLITE_ROW) {
        records.push_back(
            {use.column_int64(0), use.column_text(1), use.column_text(2), use.column_text(3)});
        code = use.step();
    }
    if (code != SQLITE_DONE) {
        return sqlite::make_error(impl_->database.get(), code, "cannot read outbox");
    }
    return records;
}

std::optional<StorageError> Storage::mark_sent(std::int64_t outbox_id) {
    const std::scoped_lock lock(impl_->mutex);
    const sqlite::StatementUse use(impl_->update_sent.get());
    if (const int bound = use.bind_text(1, format_utc_timestamp(impl_->clock->now()));
        bound != SQLITE_OK) {
        return sqlite::make_error(impl_->database.get(), bound, "cannot bind sent time");
    }
    if (const int bound = use.bind_int64(2, outbox_id); bound != SQLITE_OK) {
        return sqlite::make_error(impl_->database.get(), bound, "cannot bind outbox id");
    }
    if (const int code = use.step(); code != SQLITE_DONE) {
        return sqlite::make_error(impl_->database.get(), code, "cannot mark outbox row as sent");
    }
    return std::nullopt;
}

Result<std::uint64_t, StorageError>
Storage::prune_sent_outbox(std::chrono::system_clock::time_point cutoff) {
    const std::scoped_lock lock(impl_->mutex);
    const sqlite::StatementUse use(impl_->delete_sent.get());
    if (const int bound = use.bind_text(1, format_utc_timestamp(cutoff)); bound != SQLITE_OK) {
        return sqlite::make_error(impl_->database.get(), bound, "cannot bind cutoff");
    }
    if (const int code = use.step(); code != SQLITE_DONE) {
        return sqlite::make_error(impl_->database.get(), code, "cannot prune outbox");
    }
    return static_cast<std::uint64_t>(sqlite3_changes(impl_->database.get()));
}

std::uint64_t Storage::next_sequence(const std::string& machine_id) {
    const std::scoped_lock lock(impl_->mutex);
    const auto found = impl_->sequences.find(machine_id);
    return found == impl_->sequences.end() ? 0 : found->second;
}

StorageStatus Storage::status() {
    const std::scoped_lock lock(impl_->mutex);
    StorageStatus status;
    status.state = impl_->state;
    status.dropped_samples = impl_->dropped_samples;
    status.last_error = impl_->last_error;
    if (const auto rows = impl_->count(impl_->count_telemetry); rows.ok()) {
        status.telemetry_rows = rows.value();
    }
    if (const auto pending = impl_->count(impl_->count_pending); pending.ok()) {
        status.pending_outbox = pending.value();
    }
    return status;
}

}  // namespace machinaedge
