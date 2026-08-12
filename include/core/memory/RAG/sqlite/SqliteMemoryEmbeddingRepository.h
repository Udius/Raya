#pragma once

#include "core/memory/RAG/IMemoryEmbeddingRepository.h"
#include "core/memory/RAG/sqlite/SqliteDatabase.h"

namespace memory::sqlite {

// SQLite-реализация IMemoryEmbeddingRepository.
// Хранит embedding-векторы как BLOB в таблице memory_embeddings.
class SqliteMemoryEmbeddingRepository : public IMemoryEmbeddingRepository {
public:
    SqliteMemoryEmbeddingRepository(Database& db, int embeddingDimension);

    MemoryResult<void> saveEmbedding(
        const MemoryId& memoryId,
        const std::vector<float>& embedding) override;

    MemoryResult<std::optional<std::vector<float>>>
        findEmbedding(const MemoryId& memoryId) override;

private:
    Database& db_;
    int embeddingDimension_;
};

} // namespace memory::sqlite
