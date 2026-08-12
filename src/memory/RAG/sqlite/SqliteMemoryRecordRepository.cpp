#include "core/memory/RAG/sqlite/SqliteMemoryRecordRepository.h"

#include "core/memory/RAG/sqlite/SqliteConverters.h"
#include "core/memory/RAG/sqlite/SqliteStatement.h"

#include <sqlite3.h>

#include <algorithm>
#include <cctype>

namespace memory::sqlite {

SqliteMemoryRecordRepository::SqliteMemoryRecordRepository(Database& db)
    : db_(db) {}

MemoryResult<void> SqliteMemoryRecordRepository::save(const MemoryRecord& record) {
    sqlite3_stmt* raw = nullptr;
    // Upsert: INSERT ... ON CONFLICT(id) DO UPDATE.
    // Using UPSERT (not INSERT OR REPLACE) is critical: REPLACE would DELETE
    // the existing row and INSERT a new one, which under ON DELETE CASCADE
    // wipes all child rows (links, evidence, entity-links). UPSERT performs
    // an in-place UPDATE of the conflicting row, preserving children.
    //
    // created_at is intentionally NOT in the DO UPDATE SET: it is immutable
    // per the domain model and must keep its original value.
    const char* sql =
        "INSERT INTO memory_records "
        "(id, kind, origin, status, text, confidence, importance, sensitivity, "
        " visibility, owner_id, created_at, updated_at, observed_at, "
        " temporal_start, temporal_end, temporal_precision, "
        " attributes_json, schema_version) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(id) DO UPDATE SET "
        " kind = excluded.kind,"
        " origin = excluded.origin,"
        " status = excluded.status,"
        " text = excluded.text,"
        " confidence = excluded.confidence,"
        " importance = excluded.importance,"
        " sensitivity = excluded.sensitivity,"
        " visibility = excluded.visibility,"
        " updated_at = excluded.updated_at,"
        " observed_at = excluded.observed_at,"
        " temporal_start = excluded.temporal_start,"
        " temporal_end = excluded.temporal_end,"
        " temporal_precision = excluded.temporal_precision,"
        " attributes_json = excluded.attributes_json,"
        " schema_version = excluded.schema_version;";

    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryRecordRepository::save: prepare failed: "
                           + db_.lastError()};
    }
    Statement stmt(raw);

    int idx = 1;
    bindText(stmt.raw(), idx++, record.id().value());
    sqlite3_bind_text(stmt.raw(), idx++, toString(record.kind()), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt.raw(), idx++, toString(record.origin()), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt.raw(), idx++, toString(record.status()), -1, SQLITE_TRANSIENT);
    bindText(stmt.raw(), idx++, record.text());
    sqlite3_bind_double(stmt.raw(), idx++, static_cast<double>(record.confidence()));
    sqlite3_bind_double(stmt.raw(), idx++, static_cast<double>(record.importance()));
    sqlite3_bind_text(stmt.raw(), idx++, toString(record.sensitivity()), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt.raw(), idx++, toString(record.visibility()), -1, SQLITE_TRANSIENT);
    bindText(stmt.raw(), idx++, record.owner_id().value());
    sqlite3_bind_int64(stmt.raw(), idx++, timestampToMs(record.createdAt()));
    sqlite3_bind_int64(stmt.raw(), idx++, timestampToMs(record.updatedAt()));
    sqlite3_bind_int64(stmt.raw(), idx++, timestampToMs(record.observed_at()));

    const auto& ts = record.temporalScope();
    if (ts) {
        bindNullableInt64(stmt.raw(), idx++,
                          ts->start ? std::optional<int64_t>(timestampToMs(*ts->start))
                                    : std::nullopt);
        bindNullableInt64(stmt.raw(), idx++,
                          ts->end ? std::optional<int64_t>(timestampToMs(*ts->end))
                                  : std::nullopt);
        sqlite3_bind_text(stmt.raw(), idx++, toString(ts->precision), -1, SQLITE_TRANSIENT);
    } else {
        sqlite3_bind_null(stmt.raw(), idx++);
        sqlite3_bind_null(stmt.raw(), idx++);
        sqlite3_bind_null(stmt.raw(), idx++);
    }

    bindText(stmt.raw(), idx++, record.attributesJson());
    sqlite3_bind_int(stmt.raw(), idx++, static_cast<int>(record.schemaVersion()));

    rc = sqlite3_step(stmt.raw());
    if (rc != SQLITE_DONE) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryRecordRepository::save: step failed: "
                           + db_.lastError()};
    }

    return MemoryResult<void>{};
}

MemoryResult<std::optional<MemoryRecord>>
SqliteMemoryRecordRepository::findById(const MemoryId& id) {
    sqlite3_stmt* raw = nullptr;
    const char* sql =
        "SELECT id, kind, origin, status, text, confidence, importance, "
        "sensitivity, created_at, updated_at, temporal_start, temporal_end, "
        "temporal_precision, attributes_json, schema_version, visibility, "
        "owner_id, observed_at "
        "FROM memory_records WHERE id = ?;";

    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryRecordRepository::findById: prepare failed: "
                           + db_.lastError()};
    }
    Statement stmt(raw);
    bindText(stmt.raw(), 1, id.value());

    rc = sqlite3_step(stmt.raw());
    if (rc == SQLITE_DONE) {
        return std::optional<MemoryRecord>{};
    }
    if (rc != SQLITE_ROW) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryRecordRepository::findById: step failed: "
                           + db_.lastError()};
    }

    auto record = readRecord(stmt.raw());
    if (!record) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryRecordRepository::findById: "
                           "failed to parse record from row"};
    }

    return std::optional<MemoryRecord>{std::move(*record)};
}

MemoryResult<void> SqliteMemoryRecordRepository::updateStatus(
    const MemoryId& id, MemoryStatus status, MemoryTimestamp updatedAt) {
    sqlite3_stmt* raw = nullptr;
    const char* sql =
        "UPDATE memory_records SET status = ?, updated_at = ? "
        "WHERE id = ?;";

    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryRecordRepository::updateStatus: prepare failed: "
                           + db_.lastError()};
    }
    Statement stmt(raw);

    sqlite3_bind_text(stmt.raw(), 1, toString(status), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt.raw(), 2, timestampToMs(updatedAt));
    bindText(stmt.raw(), 3, id.value());

    rc = sqlite3_step(stmt.raw());
    if (rc != SQLITE_DONE) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryRecordRepository::updateStatus: step failed: "
                           + db_.lastError()};
    }

    if (sqlite3_changes(db_.raw()) == 0) {
        return MemoryError{MemoryErrorCode::NotFound,
                           "SqliteMemoryRecordRepository::updateStatus: "
                           "no record found with id '" + id.value() + "'"};
    }

    return MemoryResult<void>{};
}

std::optional<MemoryRecord> SqliteMemoryRecordRepository::readRecord(sqlite3_stmt* stmt) {
    const unsigned char* idText = sqlite3_column_text(stmt, 0);
    if (!idText) return std::nullopt;
    MemoryId id(reinterpret_cast<const char*>(idText));

    auto kind = parseMemoryKind(reinterpret_cast<const char*>(
        sqlite3_column_text(stmt, 1)));
    if (!kind) return std::nullopt;

    auto origin = parseMemoryOrigin(reinterpret_cast<const char*>(
        sqlite3_column_text(stmt, 2)));
    if (!origin) return std::nullopt;

    auto status = parseMemoryStatus(reinterpret_cast<const char*>(
        sqlite3_column_text(stmt, 3)));
    if (!status) return std::nullopt;

    const unsigned char* textPtr = sqlite3_column_text(stmt, 4);
    if (!textPtr) return std::nullopt;
    std::string text(reinterpret_cast<const char*>(textPtr));

    // Domain invariant: text must not be empty or whitespace-only.
    // Defensively reject any corrupted/empty text read from the database
    // rather than returning a record that violates the invariant.
    if (text.empty()) {
        return std::nullopt;
    }
    if (std::all_of(text.begin(), text.end(),
                    [](unsigned char c) { return std::isspace(c); })) {
        return std::nullopt;
    }

    float confidence = static_cast<float>(sqlite3_column_double(stmt, 5));
    float importance = static_cast<float>(sqlite3_column_double(stmt, 6));

    auto sensitivity = parseSensitivity(reinterpret_cast<const char*>(
        sqlite3_column_text(stmt, 7)));
    if (!sensitivity) return std::nullopt;

    auto createdAt = msToTimestamp(sqlite3_column_int64(stmt, 8));
    auto updatedAt = msToTimestamp(sqlite3_column_int64(stmt, 9));

    auto tempStart = columnNullableInt64(stmt, 10);
    auto tempEnd = columnNullableInt64(stmt, 11);
    auto tempPrecisionRaw = columnNullableText(stmt, 12);

    std::optional<TemporalScope> temporalScope;
    if (tempStart || tempEnd || tempPrecisionRaw) {
        TemporalScope ts;
        if (tempStart) ts.start = msToTimestamp(*tempStart);
        if (tempEnd) ts.end = msToTimestamp(*tempEnd);
        if (tempPrecisionRaw) {
            auto p = parseTimePrecision(tempPrecisionRaw->c_str());
            ts.precision = p.value_or(TimePrecision::Unknown);
        } else {
            ts.precision = TimePrecision::Unknown;
        }
        temporalScope = ts;
    }

    const unsigned char* attrPtr = sqlite3_column_text(stmt, 13);
    std::string attributesJson = attrPtr
        ? reinterpret_cast<const char*>(attrPtr) : "";

    std::uint32_t schemaVersion =
        static_cast<std::uint32_t>(sqlite3_column_int(stmt, 14));

    auto visRaw = columnNullableText(stmt, 15);
    std::optional<memory::Visibility> visibilityOpt;
    if (visRaw) {
        visibilityOpt = parseVisibility(visRaw->c_str());
    }
    if (!visibilityOpt) {
        return std::nullopt;
    }

    const unsigned char* ownerIdText = sqlite3_column_text(stmt, 16);
    if (!ownerIdText) return std::nullopt;
    EntityId owner_id(reinterpret_cast<const char*>(ownerIdText));

    auto observedAt = msToTimestamp(sqlite3_column_int64(stmt, 17));

    return MemoryRecord::reconstitute(
        id.value(), *kind, *origin, *status, text, confidence, importance,
        *sensitivity, *visibilityOpt, owner_id.value(), createdAt, updatedAt,
        observedAt, temporalScope, attributesJson, schemaVersion);
}

} // namespace memory::sqlite
