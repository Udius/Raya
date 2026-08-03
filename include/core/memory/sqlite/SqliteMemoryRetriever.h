#pragma once

#include "core/memory/IMemoryRetriever.h"
#include "core/memory/sqlite/SqliteDatabase.h"

#include <memory>
#include <string>

namespace memory::sqlite {

// FTS5-based implementation of IMemoryRetriever.
//
// Uses the memory_records_fts FTS5 virtual table for full-text search,
// joined with memory_records for status filtering.
//
// Thread-safety: not thread-safe. Requires external synchronization if
// the underlying Database is accessed from multiple threads.
class SqliteMemoryRetriever : public memory::IMemoryRetriever {
public:
    explicit SqliteMemoryRetriever(Database& db);

    memory::MemoryResult<memory::MemoryContext> retrieve(
        const std::string& userQuery,
        int maxResults,
        int maxContextChars) override;

private:
    // Sanitize user text for safe use in FTS5 MATCH clause.
    // Escapes double quotes and wraps the entire query as a phrase.
    // Returns empty string if the result would be empty or unsafe.
    static std::string sanitizeForFts(const std::string& text);

    Database& db_;
};

} // namespace memory::sqlite