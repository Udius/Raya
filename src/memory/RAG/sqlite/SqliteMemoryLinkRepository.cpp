#include "core/memory/RAG/sqlite/SqliteMemoryLinkRepository.h"

#include "core/memory/RAG/sqlite/SqliteConverters.h"
#include "core/memory/RAG/sqlite/SqliteStatement.h"

#include <sqlite3.h>

namespace memory::sqlite {

SqliteMemoryLinkRepository::SqliteMemoryLinkRepository(Database& db)
    : db_(db) {}

MemoryResult<void> SqliteMemoryLinkRepository::save(const MemoryLink& link) {
    sqlite3_stmt* raw = nullptr;
    const char* sql =
        "INSERT OR REPLACE INTO memory_links "
        "(from_id, to_id, type) VALUES (?, ?, ?);";

    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryLinkRepository::save: prepare failed: "
                           + db_.lastError()};
    }
    Statement stmt(raw);

    bindText(stmt.raw(), 1, link.from().value());
    bindText(stmt.raw(), 2, link.to().value());
    sqlite3_bind_text(stmt.raw(), 3, toString(link.type()), -1, SQLITE_TRANSIENT);

    rc = sqlite3_step(stmt.raw());
    if (rc != SQLITE_DONE) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryLinkRepository::save: step failed: "
                           + db_.lastError()};
    }

    return MemoryResult<void>{};
}

MemoryResult<std::vector<MemoryLink>>
SqliteMemoryLinkRepository::findOutgoing(const MemoryId& from) {
    sqlite3_stmt* raw = nullptr;
    const char* sql =
        "SELECT from_id, to_id, type "
        "FROM memory_links WHERE from_id = ? "
        "ORDER BY to_id ASC, type ASC;";

    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryLinkRepository::findOutgoing: "
                           "prepare failed: " + db_.lastError()};
    }
    Statement stmt(raw);
    bindText(stmt.raw(), 1, from.value());

    std::vector<MemoryLink> results;

    while (true) {
        rc = sqlite3_step(stmt.raw());
        if (rc == SQLITE_DONE) break;
        if (rc != SQLITE_ROW) {
            return MemoryError{MemoryErrorCode::RepositoryFailure,
                               "SqliteMemoryLinkRepository::findOutgoing: "
                               "step failed: " + db_.lastError()};
        }

        const unsigned char* fromText = sqlite3_column_text(stmt.raw(), 0);
        if (!fromText) continue;
        MemoryId fromId(reinterpret_cast<const char*>(fromText));

        const unsigned char* toText = sqlite3_column_text(stmt.raw(), 1);
        if (!toText) continue;
        MemoryId toId(reinterpret_cast<const char*>(toText));

        auto type = parseMemoryLinkType(reinterpret_cast<const char*>(
            sqlite3_column_text(stmt.raw(), 2)));
        if (!type) continue;

        auto linkRes = MemoryLink::create(fromId, toId, *type);
        if (linkRes.ok()) {
            results.push_back(linkRes.value());
        }
    }

    return results;
}

MemoryResult<std::vector<MemoryLink>>
SqliteMemoryLinkRepository::findIncoming(const MemoryId& to) {
    sqlite3_stmt* raw = nullptr;
    const char* sql =
        "SELECT from_id, to_id, type "
        "FROM memory_links WHERE to_id = ? "
        "ORDER BY from_id ASC, type ASC;";

    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "SqliteMemoryLinkRepository::findIncoming: "
                           "prepare failed: " + db_.lastError()};
    }
    Statement stmt(raw);
    bindText(stmt.raw(), 1, to.value());

    std::vector<MemoryLink> results;

    while (true) {
        rc = sqlite3_step(stmt.raw());
        if (rc == SQLITE_DONE) break;
        if (rc != SQLITE_ROW) {
            return MemoryError{MemoryErrorCode::RepositoryFailure,
                               "SqliteMemoryLinkRepository::findIncoming: "
                               "step failed: " + db_.lastError()};
        }

        const unsigned char* fromText = sqlite3_column_text(stmt.raw(), 0);
        if (!fromText) continue;
        MemoryId fromId(reinterpret_cast<const char*>(fromText));

        const unsigned char* toText = sqlite3_column_text(stmt.raw(), 1);
        if (!toText) continue;
        MemoryId toId(reinterpret_cast<const char*>(toText));

        auto type = parseMemoryLinkType(reinterpret_cast<const char*>(
            sqlite3_column_text(stmt.raw(), 2)));
        if (!type) continue;

        auto linkRes = MemoryLink::create(fromId, toId, *type);
        if (linkRes.ok()) {
            results.push_back(linkRes.value());
        }
    }

    return results;
}

} // namespace memory::sqlite
