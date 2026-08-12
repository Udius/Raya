#include "core/memory/RAG/sqlite/SqliteMemoryEvidenceRepository.h"

#include "core/memory/RAG/sqlite/SqliteConverters.h"
#include "core/memory/RAG/sqlite/SqliteStatement.h"

#include <sqlite3.h>

namespace memory::sqlite {

SqliteMemoryEvidenceRepository::SqliteMemoryEvidenceRepository(Database& db)
    : db_(db) {}

MemoryResult<void> SqliteMemoryEvidenceRepository::save(const MemoryEvidence& evidence) {
    sqlite3_stmt* raw = nullptr;
    const char* sql =
        "INSERT OR REPLACE INTO memory_evidence "
        "(id, memory_id, type, source_ref, excerpt, created_at) "
        "VALUES (?, ?, ?, ?, ?, ?);";

    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryEvidenceRepository::save: prepare failed: "
                           + db_.lastError()};
    }
    Statement stmt(raw);

    bindText(stmt.raw(), 1, evidence.id.value());
    bindText(stmt.raw(), 2, evidence.memoryId.value());
    sqlite3_bind_text(stmt.raw(), 3, toString(evidence.type), -1, SQLITE_TRANSIENT);
    bindText(stmt.raw(), 4, evidence.sourceRef.value());
    bindNullableText(stmt.raw(), 5, evidence.excerpt);
    sqlite3_bind_int64(stmt.raw(), 6, timestampToMs(evidence.createdAt));

    rc = sqlite3_step(stmt.raw());
    if (rc != SQLITE_DONE) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryEvidenceRepository::save: step failed: "
                           + db_.lastError()};
    }

    return MemoryResult<void>{};
}

MemoryResult<std::vector<MemoryEvidence>>
SqliteMemoryEvidenceRepository::findByMemoryId(const MemoryId& memoryId) {
    sqlite3_stmt* raw = nullptr;
    const char* sql =
        "SELECT id, memory_id, type, source_ref, excerpt, created_at "
        "FROM memory_evidence WHERE memory_id = ? "
        "ORDER BY created_at ASC, id ASC;";

    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryEvidenceRepository::findByMemoryId: "
                           "prepare failed: " + db_.lastError()};
    }
    Statement stmt(raw);
    bindText(stmt.raw(), 1, memoryId.value());

    std::vector<MemoryEvidence> results;

    while (true) {
        rc = sqlite3_step(stmt.raw());
        if (rc == SQLITE_DONE) break;
        if (rc != SQLITE_ROW) {
            return MemoryError{MemoryErrorCode::RepositoryFailure,
                               "SqliteMemoryEvidenceRepository::findByMemoryId: "
                               "step failed: " + db_.lastError()};
        }

        const unsigned char* idText = sqlite3_column_text(stmt.raw(), 0);
        if (!idText) continue;
        EvidenceId id(reinterpret_cast<const char*>(idText));

        const unsigned char* memIdText = sqlite3_column_text(stmt.raw(), 1);
        if (!memIdText) continue;
        MemoryId memId(reinterpret_cast<const char*>(memIdText));

        auto type = parseEvidenceType(reinterpret_cast<const char*>(
            sqlite3_column_text(stmt.raw(), 2)));
        if (!type) continue;

        const unsigned char* srcRefText = sqlite3_column_text(stmt.raw(), 3);
        if (!srcRefText) continue;
        ExternalRef sourceRef(reinterpret_cast<const char*>(srcRefText));

        auto excerpt = columnNullableText(stmt.raw(), 4);
        auto createdAt = msToTimestamp(sqlite3_column_int64(stmt.raw(), 5));

        results.push_back(MemoryEvidence{
            id, memId, *type, sourceRef, excerpt, createdAt
        });
    }

    return results;
}

} // namespace memory::sqlite
