#pragma once

#include "core/memory/RAG/IMemoryRetriever.h"
#include "core/memory/RAG/MemoryFacade.h"
#include "core/memory/RAG/MemoryTypes.h"
#include "core/memory/RAG/sqlite/SqliteDatabase.h"
#include "core/memory/RAG/sqlite/SqliteMemoryEmbeddingRepository.h"
#include "core/memory/RAG/sqlite/SqliteMemoryEntityLinkRepository.h"
#include "core/memory/RAG/sqlite/SqliteMemoryEvidenceRepository.h"
#include "core/memory/RAG/sqlite/SqliteMemoryLinkRepository.h"
#include "core/memory/RAG/sqlite/SqliteMemoryRecordRepository.h"
#include "core/memory/RAG/sqlite/SqliteRetrievalEngine.h"

#include <memory>
#include <string>

class EmbeddingClient;
namespace memory { class EmbeddingService; }

namespace memory::sqlite {

// Composition root for the Memory SQLite storage stack.
//
// Owns, in correct lifetime order:
//   1. the Database connection,
//   2. the four SQLite repositories (which hold a reference to the Database),
//   3. the EmbeddingRepository (which holds a reference to the Database),
//   4. the EmbeddingService (which holds references to EmbeddingClient and EmbeddingRepository),
//   5. the MemoryFacade (which holds references to the repositories and EmbeddingService),
//   6. the retriever (which holds references to Database and EmbeddingService).
//
// The connection therefore outlives the repositories and the facade. All
// repositories share the same connection, so transactions issued via
// database() cover operations performed through the facade.
//
// Construction is performed by open(), which:
//   - creates the parent directory of the database file if needed;
//   - opens the SQLite database (no implicit in-memory fallback);
//   - applies pending migrations;
//   - wires the repositories, embedding service and facade.
//
// On any failure open() returns a MemoryError and leaves no partially
// constructed stack.
class MemoryStorage {
public:
    /// Opens the database at `dbPath`, runs migrations and builds the stack.
    /// @param dbPath Path to the SQLite database file.
    /// @param embeddingClient Optional embedding client for semantic search.
    ///   If nullptr, the engine operates in lexical-only mode.
    /// @param alpha Weight for lexical score (1-alpha is weight for semantic).
    /// @param topKVector Number of semantic candidates to consider.
    /// Returns a fully wired MemoryStorage, or a MemoryError on failure.
    static MemoryResult<std::unique_ptr<MemoryStorage>>
    open(const std::string& dbPath,
         std::shared_ptr<EmbeddingClient> embeddingClient = nullptr,
         double alpha = 0.5,
         int topKVector = 30);

    ~MemoryStorage();

    MemoryStorage(const MemoryStorage&) = delete;
    MemoryStorage& operator=(const MemoryStorage&) = delete;

    // Access the underlying connection (e.g. for runInTransaction).
    Database& database() noexcept { return *db_; }

    // Access the application-level facade.
    memory::MemoryFacade& facade() noexcept { return *facade_; }

    // Access the read-only retriever (FTS5-based lexical search).
    // The retriever is owned by MemoryStorage and remains valid for the
    // lifetime of the storage instance.
    memory::IMemoryRetriever& retriever() const noexcept { return *retriever_; }

private:
    MemoryStorage(std::unique_ptr<Database> db,
                  std::unique_ptr<SqliteMemoryRecordRepository> recordRepo,
                  std::unique_ptr<SqliteMemoryEvidenceRepository> evidenceRepo,
                  std::unique_ptr<SqliteMemoryEntityLinkRepository> entityLinkRepo,
                  std::unique_ptr<SqliteMemoryLinkRepository> linkRepo,
                  std::unique_ptr<memory::sqlite::SqliteMemoryEmbeddingRepository> embeddingRepo,
                  std::unique_ptr<memory::MemoryFacade> facade,
                  std::unique_ptr<SqliteRetrievalEngine> retriever,
                  std::unique_ptr<memory::EmbeddingService> embeddingService,
                  std::shared_ptr<EmbeddingClient> embeddingClient);

    // Order matters: db_ must be declared first (destroyed last) so that the
    // connection outlives the repositories, the facade and the retriever.
    std::unique_ptr<Database> db_;
    std::unique_ptr<SqliteMemoryRecordRepository> recordRepo_;
    std::unique_ptr<SqliteMemoryEvidenceRepository> evidenceRepo_;
    std::unique_ptr<SqliteMemoryEntityLinkRepository> entityLinkRepo_;
    std::unique_ptr<SqliteMemoryLinkRepository> linkRepo_;
    std::unique_ptr<memory::sqlite::SqliteMemoryEmbeddingRepository> embeddingRepo_;
    std::unique_ptr<memory::MemoryFacade> facade_;
    std::unique_ptr<SqliteRetrievalEngine> retriever_;

    // EmbeddingService must live inside MemoryStorage — both facade_ and
    // retriever_ hold raw pointers to it.
    std::unique_ptr<memory::EmbeddingService> embeddingService_;

    // EmbeddingClient is shared with other components (e.g. WorkingMemory).
    // We keep a shared_ptr here to ensure it lives for the lifetime of MemoryStorage.
    std::shared_ptr<EmbeddingClient> embeddingClient_;
};

} // namespace memory::sqlite
