#include "core/memory/sqlite/SqliteMemoryRetriever.h"

#include "core/memory/sqlite/SqliteConverters.h"
#include "core/memory/sqlite/SqliteStatement.h"

#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <sstream>

namespace memory::sqlite {

SqliteMemoryRetriever::SqliteMemoryRetriever(Database& db)
    : db_(db) {}

std::string SqliteMemoryRetriever::sanitizeForFts(const std::string& text) {
    // Split the query into individual terms, wrap each in double quotes,
    // and join with spaces. This prevents FTS5 operators (AND, OR, NOT,
    // NEAR, *, (, ), etc.) from being interpreted while still allowing
    // implicit AND matching between terms.
    //
    // Example: "cat mat"  -> "\"cat\" \"mat\""
    //          "cat -dog" -> "\"cat\" \"-dog\""
    //          "cat AND mat" -> "\"cat\" \"AND\" \"mat\""
    //
    // Each term is exactly matched as a phrase, so FTS operators inside
    // a term are treated as literal text. The implicit AND between terms
    // ensures that all terms must appear in the document (but not adjacent).
    std::string sanitized;
    sanitized.reserve(text.size() * 2 + 16);

    auto addTerm = [&](const std::string& term) {
        if (term.empty()) return;
        if (!sanitized.empty()) sanitized += ' ';
        sanitized += '"';
        for (char c : term) {
            if (c == '"') {
                sanitized += "\"\"";
            } else {
                sanitized += c;
            }
        }
        sanitized += '"';
    };

    std::string current;
    for (char c : text) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            addTerm(current);
            current.clear();
        } else {
            current += c;
        }
    }
    addTerm(current);

    return sanitized;
}

memory::MemoryResult<memory::MemoryContext>
SqliteMemoryRetriever::retrieve(const std::string& userQuery,
                                int maxResults,
                                int maxContextChars) {
    // Empty or whitespace-only query → empty result.
    if (maxResults <= 0) {
        return memory::MemoryContext{};
    }

    std::string ftsQuery = sanitizeForFts(userQuery);
    if (ftsQuery.empty()) {
        return memory::MemoryContext{};
    }

    // ORDER BY rank (BM25), then by rowid for deterministic tie-breaking.
    // When BM25 scores are equal (or indistinguishable due to floating-point
    // precision), rowid provides a stable, unique ordering.
    //
    // Sensitivity filter: Confidential records are NEVER sent to the LLM.
    // This is the minimal safe rule. Ordinary and Personal are allowed.
    // Future: make this configurable via an allowlist.
    const char* sql =
        "SELECT r.id, r.kind, r.origin, r.status, r.text, "
        "       r.confidence, r.importance, r.sensitivity, "
        "       r.created_at, r.updated_at, r.temporal_start, r.temporal_end, "
        "       r.temporal_precision, r.attributes_json, r.schema_version "
        "FROM memory_records_fts f "
        "JOIN memory_records r ON r.rowid = f.rowid "
        "WHERE memory_records_fts MATCH ? "
        "  AND r.status = 'Active' "
        "  AND r.sensitivity != 'Confidential' "
        "ORDER BY rank, r.rowid "
        "LIMIT ?;";

    sqlite3_stmt* raw = nullptr;
    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return memory::MemoryError{
            memory::MemoryErrorCode::RepositoryFailure,
            "MemoryRetriever: prepare failed: " + db_.lastError()};
    }
    memory::sqlite::Statement stmt(raw);

    // Bind the sanitized query.
    sqlite3_bind_text(stmt.raw(), 1, ftsQuery.c_str(),
                      static_cast<int>(ftsQuery.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt.raw(), 2, maxResults);

    memory::MemoryContext result;
    result.items.reserve(std::min(maxResults, 50));

    // The retriever does NOT enforce the character budget. That is done by
    // LLMMessageHandler::buildMemoryContextMessage(), which has access to
    // the full serialized message format (header + JSON + escaping).
    // Here we simply return up to maxResults items.
    while (true) {
        rc = sqlite3_step(stmt.raw());
        if (rc == SQLITE_DONE) break;
        if (rc != SQLITE_ROW) {
            return memory::MemoryError{
                memory::MemoryErrorCode::RepositoryFailure,
                "MemoryRetriever: step failed: " + db_.lastError()};
        }

        // Use readRecord logic from the record repository to parse the row.
        const unsigned char* idText = sqlite3_column_text(stmt.raw(), 0);
        if (!idText) continue;

        const unsigned char* textPtr = sqlite3_column_text(stmt.raw(), 4);
        if (!textPtr) continue;
        std::string text(reinterpret_cast<const char*>(textPtr));

        // Defensive: reject empty or whitespace-only text.
        if (text.empty()) continue;
        if (std::all_of(text.begin(), text.end(),
                        [](unsigned char c) { return std::isspace(c); })) {
            continue;
        }

        // Parse kind and sensitivity for the item.
        auto kind = parseMemoryKind(reinterpret_cast<const char*>(
            sqlite3_column_text(stmt.raw(), 1)));
        auto sensitivity = parseSensitivity(reinterpret_cast<const char*>(
            sqlite3_column_text(stmt.raw(), 7)));

        result.items.push_back(memory::MemoryContextItem{
            std::move(text),
            static_cast<float>(sqlite3_column_double(stmt.raw(), 5)),
            static_cast<float>(sqlite3_column_double(stmt.raw(), 6)),
            kind.value_or(memory::MemoryKind::Fact),
            sensitivity.value_or(memory::Sensitivity::Ordinary)
        });
    }

    return result;
}

} // namespace memory::sqlite