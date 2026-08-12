#include "core/memory/RAG/sqlite/SqliteMemoryEmbeddingRepository.h"
#include "core/memory/RAG/sqlite/SqliteConverters.h"
#include "core/memory/RAG/sqlite/SqliteStatement.h"

#include <sqlite3.h>
#include <cstring>

namespace memory::sqlite {

SqliteMemoryEmbeddingRepository::SqliteMemoryEmbeddingRepository(Database& db, int embeddingDimension)
    : db_(db)
    , embeddingDimension_(embeddingDimension) {}

MemoryResult<void> SqliteMemoryEmbeddingRepository::saveEmbedding(
    const MemoryId& memoryId,
    const std::vector<float>& embedding) {
    
    // Размер вектора берётся из EmbeddingClient.
    const size_t expectedSize = static_cast<size_t>(embeddingDimension_);
    if (embedding.size() != expectedSize) {
        return MemoryError{
            MemoryErrorCode::InvalidArgument,
            "saveEmbedding: expected " + std::to_string(expectedSize) +
                " floats, got " + std::to_string(embedding.size())};
    }

    const char* sql =
        "INSERT OR REPLACE INTO memory_embeddings (memory_id, embedding) "
        "VALUES (?, ?)";

    sqlite3_stmt* raw = nullptr;
    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return MemoryError{
            MemoryErrorCode::RepositoryFailure,
            "saveEmbedding: failed to prepare statement: " +
                std::string(sqlite3_errmsg(db_.raw()))};
    }
    Statement stmt(raw);

    bindText(stmt.raw(), 1, memoryId.value());
    bindBlob(stmt.raw(), 2, embedding);

    rc = sqlite3_step(stmt.raw());
    if (rc != SQLITE_DONE) {
        return MemoryError{
            MemoryErrorCode::RepositoryFailure,
            "saveEmbedding: statement execution failed: " +
                std::string(sqlite3_errmsg(db_.raw()))};
    }

    return MemoryResult<void>{};
}

MemoryResult<std::optional<std::vector<float>>>
SqliteMemoryEmbeddingRepository::findEmbedding(
    const MemoryId& memoryId) {
    
    const char* sql =
        "SELECT embedding FROM memory_embeddings WHERE memory_id = ?";

    sqlite3_stmt* raw = nullptr;
    int rc = sqlite3_prepare_v2(db_.raw(), sql, -1, &raw, nullptr);
    if (rc != SQLITE_OK) {
        return MemoryError{
            MemoryErrorCode::RepositoryFailure,
            "findEmbedding: failed to prepare statement: " +
                std::string(sqlite3_errmsg(db_.raw()))};
    }
    Statement stmt(raw);

    bindText(stmt.raw(), 1, memoryId.value());

    rc = sqlite3_step(stmt.raw());
    if (rc == SQLITE_DONE) {
        return std::optional<std::vector<float>>{};
    }
    if (rc != SQLITE_ROW) {
        return MemoryError{
            MemoryErrorCode::RepositoryFailure,
            "findEmbedding: statement execution failed: " +
                std::string(sqlite3_errmsg(db_.raw()))};
    }

    auto embedding = columnBlobVector(stmt.raw(), 0);
    return embedding;
}

} // namespace memory::sqlite
