#include "core/memory/RAG/sqlite/SqliteMemoryEntityLinkRepository.h"

#include "core/memory/RAG/sqlite/SqliteConverters.h"
#include "core/memory/RAG/sqlite/SqliteStatement.h"

#include <sqlite3.h>

namespace memory::sqlite {

SqliteMemoryEntityLinkRepository::SqliteMemoryEntityLinkRepository(Database& db)
    : db_(db) {}

MemoryResult<void> SqliteMemoryEntityLinkRepository::save(const MemoryEntityLink& link) {
    sqlite3_stmt* raw = nullptr;
    const char* sql =
        "INSERT OR REPLACE INTO memory_entity_links "
        "(memory_id, entity_id, role) VALUES (?, ?, ?);";

    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryEntityLinkRepository::save: prepare failed: "
                           + db_.lastError()};
    }
    Statement stmt(raw);

    bindText(stmt.raw(), 1, link.memoryId.value());
    bindText(stmt.raw(), 2, link.entityId.value());
    sqlite3_bind_text(stmt.raw(), 3, toString(link.role), -1, SQLITE_TRANSIENT);

    rc = sqlite3_step(stmt.raw());
    if (rc != SQLITE_DONE) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryEntityLinkRepository::save: step failed: "
                           + db_.lastError()};
    }

    return MemoryResult<void>{};
}

MemoryResult<std::vector<MemoryEntityLink>>
SqliteMemoryEntityLinkRepository::findByMemoryId(const MemoryId& memoryId) {
    sqlite3_stmt* raw = nullptr;
    const char* sql =
        "SELECT memory_id, entity_id, role "
        "FROM memory_entity_links WHERE memory_id = ? "
        "ORDER BY entity_id ASC, role ASC;";

    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryEntityLinkRepository::findByMemoryId: "
                           "prepare failed: " + db_.lastError()};
    }
    Statement stmt(raw);
    bindText(stmt.raw(), 1, memoryId.value());

    std::vector<MemoryEntityLink> results;

    while (true) {
        rc = sqlite3_step(stmt.raw());
        if (rc == SQLITE_DONE) break;
        if (rc != SQLITE_ROW) {
            return MemoryError{MemoryErrorCode::RepositoryFailure,
                               "SqliteMemoryEntityLinkRepository::findByMemoryId: "
                               "step failed: " + db_.lastError()};
        }

        const unsigned char* memText = sqlite3_column_text(stmt.raw(), 0);
        if (!memText) continue;
        MemoryId memId(reinterpret_cast<const char*>(memText));

        const unsigned char* entityText = sqlite3_column_text(stmt.raw(), 1);
        if (!entityText) continue;
        EntityId entityId(reinterpret_cast<const char*>(entityText));

        auto role = parseEntityRole(reinterpret_cast<const char*>(
            sqlite3_column_text(stmt.raw(), 2)));
        if (!role) continue;

        results.push_back(MemoryEntityLink{memId, entityId, *role});
    }

    return results;
}

MemoryResult<std::vector<MemoryEntityLink>>
SqliteMemoryEntityLinkRepository::findByEntityId(const EntityId& entityId) {
    sqlite3_stmt* raw = nullptr;
    const char* sql =
        "SELECT memory_id, entity_id, role "
        "FROM memory_entity_links WHERE entity_id = ? "
        "ORDER BY memory_id ASC, role ASC;";

    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryEntityLinkRepository::findByEntityId: "
                           "prepare failed: " + db_.lastError()};
    }
    Statement stmt(raw);
    bindText(stmt.raw(), 1, entityId.value());

    std::vector<MemoryEntityLink> results;

    while (true) {
        rc = sqlite3_step(stmt.raw());
        if (rc == SQLITE_DONE) break;
        if (rc != SQLITE_ROW) {
            return MemoryError{MemoryErrorCode::RepositoryFailure,
                               "SqliteMemoryEntityLinkRepository::findByEntityId: "
                               "step failed: " + db_.lastError()};
        }

        const unsigned char* memText = sqlite3_column_text(stmt.raw(), 0);
        if (!memText) continue;
        MemoryId memId(reinterpret_cast<const char*>(memText));

        const unsigned char* entityText = sqlite3_column_text(stmt.raw(), 1);
        if (!entityText) continue;
        EntityId entId(reinterpret_cast<const char*>(entityText));

        auto role = parseEntityRole(reinterpret_cast<const char*>(
            sqlite3_column_text(stmt.raw(), 2)));
        if (!role) continue;

        results.push_back(MemoryEntityLink{memId, entId, *role});
    }

    return results;
}

} // namespace memory::sqlite
