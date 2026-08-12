#pragma once

#include "core/memory/RAG/EmbeddingService.h"
#include "core/memory/RAG/IMemoryRetriever.h"
#include "core/memory/RAG/sqlite/SqliteDatabase.h"

#include <memory>
#include <string>

namespace memory::sqlite {

// FTS5-based implementation of IMemoryRetriever with access control.
//
// Applies the following access policy:
//   (visibility = 'OwnerOnly' AND owner_id = user_id)
//   OR (visibility = 'SharedKnowledge')
// RayaOnly records are always excluded.
//
// Supports both lexical (FTS5) and semantic (embedding-based) search.
// Hybrid mode combines both channels with configurable weighting (alpha).
//
// Thread-safety: not thread-safe. Requires external synchronization if the
// underlying Database is accessed from multiple threads.
class SqliteRetrievalEngine : public IMemoryRetriever {
public:
    /// @param db Database connection
    /// @param embeddingService Service for generating embeddings (can be nullptr)
    /// @param alpha Weight for lexical score (1-alpha is weight for semantic)
    /// @param topKVector Number of semantic candidates to consider
    SqliteRetrievalEngine(Database& db,
                          EmbeddingService* embeddingService = nullptr,
                          double alpha = 0.5,
                          int topKVector = 30);

    MemoryResult<RetrievalResult> retrieve(
        const std::string& query,
        const EntityId& user_id) override;

private:
    // Normalise query: trim, lowercase, strip control characters,
    // escape FTS operators so user input is treated as literal text.
    static std::string normaliseQuery(const std::string& text);

    // Parse a single row from the FTS result into RetrievalCandidate.
    static RetrievalCandidate parseCandidate(sqlite3_stmt* stmt,
                                             double lexical_score);

    // Compute cosine similarity between two vectors.
    static double cosineSimilarity(const std::vector<float>& a,
                                   const std::vector<float>& b);

    // Apply min-max normalization to a vector of scores.
    static void minMaxNormalize(std::vector<double>& scores);

    Database& db_;
    EmbeddingService* embeddingService_;
    double alpha_;
    int topKVector_;
};

} // namespace memory::sqlite
