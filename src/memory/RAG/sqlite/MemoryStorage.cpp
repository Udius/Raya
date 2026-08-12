#include "core/memory/RAG/sqlite/MemoryStorage.h"

#include "EmbeddingClient.h"
#include "core/memory/RAG/EmbeddingService.h"
#include "core/memory/RAG/sqlite/MigrationRunner.h"
#include "core/memory/RAG/sqlite/SqliteMemoryEmbeddingRepository.h"
#include "core/memory/RAG/sqlite/SqliteRetrievalEngine.h"
#include "core/memory/RAG/sqlite/Transaction.h"

#include <filesystem>
#include <system_error>

namespace memory::sqlite {

MemoryStorage::MemoryStorage(std::unique_ptr<Database> db,
                              std::unique_ptr<SqliteMemoryRecordRepository> recordRepo,
                              std::unique_ptr<SqliteMemoryEvidenceRepository> evidenceRepo,
                              std::unique_ptr<SqliteMemoryEntityLinkRepository> entityLinkRepo,
                              std::unique_ptr<SqliteMemoryLinkRepository> linkRepo,
                              std::unique_ptr<memory::sqlite::SqliteMemoryEmbeddingRepository> embeddingRepo,
                              std::unique_ptr<memory::MemoryFacade> facade,
                              std::unique_ptr<SqliteRetrievalEngine> retriever,
                              std::unique_ptr<memory::EmbeddingService> embeddingService,
                              std::shared_ptr<EmbeddingClient> embeddingClient)
    : db_(std::move(db))
    , recordRepo_(std::move(recordRepo))
    , evidenceRepo_(std::move(evidenceRepo))
    , entityLinkRepo_(std::move(entityLinkRepo))
    , linkRepo_(std::move(linkRepo))
    , embeddingRepo_(std::move(embeddingRepo))
    , facade_(std::move(facade))
    , retriever_(std::move(retriever))
    , embeddingService_(std::move(embeddingService))
    , embeddingClient_(std::move(embeddingClient)) {}

MemoryStorage::~MemoryStorage() = default;

MemoryResult<std::unique_ptr<MemoryStorage>>
MemoryStorage::open(const std::string& dbPath,
                    std::shared_ptr<EmbeddingClient> embeddingClient,
                    double alpha,
                    int topKVector) {
    // 1. Create the parent directory if a non-empty directory component exists.
    {
        std::filesystem::path dbFile(dbPath);
        auto parent = dbFile.parent_path();
        if (!parent.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(parent, ec);
            if (ec) {
                return MemoryError{
                    MemoryErrorCode::RepositoryFailure,
                    "MemoryStorage: failed to create database directory '"
                        + parent.string() + "': " + ec.message()};
            }
            // Guard against the case where parent exists but is not a directory
            // (create_directories may not set error_code in that situation).
            if (!std::filesystem::is_directory(parent, ec)) {
                return MemoryError{
                    MemoryErrorCode::RepositoryFailure,
                    "MemoryStorage: database directory '"
                        + parent.string() + "' is not a directory"};
            }
        }
    }

    // 2. Open the database. No implicit in-memory fallback.
    std::unique_ptr<Database> db;
    try {
        db = std::make_unique<Database>(dbPath);
    } catch (const std::exception& e) {
        return MemoryError{
            MemoryErrorCode::RepositoryFailure,
            "MemoryStorage: failed to open database '" + dbPath
                + "': " + e.what()};
    }

    // 3. Run migrations before constructing any repository/facade.
    auto migResult = runMigrations(*db);
    if (!migResult.ok) {
        return MemoryError{
            MemoryErrorCode::RepositoryFailure,
            "MemoryStorage: migration failed: " + migResult.errorMessage};
    }

    // 4. Wire repositories and facade. All repositories share the same
    //    connection; the facade holds references to the repositories.
    auto recordRepo = std::make_unique<SqliteMemoryRecordRepository>(*db);
    auto evidenceRepo = std::make_unique<SqliteMemoryEvidenceRepository>(*db);
    auto entityLinkRepo = std::make_unique<SqliteMemoryEntityLinkRepository>(*db);
    auto linkRepo = std::make_unique<SqliteMemoryLinkRepository>(*db);

    // 5. Wire embedding repository and service (if embedding client is provided).
    std::unique_ptr<memory::sqlite::SqliteMemoryEmbeddingRepository> embeddingRepo;
    std::unique_ptr<memory::EmbeddingService> embeddingService;
    
    if (embeddingClient) {
        embeddingRepo = std::make_unique<memory::sqlite::SqliteMemoryEmbeddingRepository>(
            *db, embeddingClient->dimension());
        embeddingService = std::make_unique<memory::EmbeddingService>(
            *embeddingClient, *embeddingRepo);
    }

    // 6. Create facade with optional embedding service.
    auto facade = std::make_unique<memory::MemoryFacade>(
        *recordRepo, *evidenceRepo, *entityLinkRepo, *linkRepo,
        // Transaction runner: все составные операции фасада выполняются
        // в одной транзакции.
        [db = db.get()](memory::TransactionCallback fn) {
            return memory::sqlite::runInTransaction(*db, std::move(fn));
        },
        embeddingService ? embeddingService.get() : nullptr);

    // 7. Create retriever with optional embedding service.
    auto retriever = std::make_unique<SqliteRetrievalEngine>(
        *db, embeddingService ? embeddingService.get() : nullptr, alpha, topKVector);

    // 8. Return the fully wired MemoryStorage.
    //    embeddingService_ is stored inside MemoryStorage so that its pointer
    //    remains valid for the lifetime of the instance (used by facade_ and
    //    retriever_).
    return std::unique_ptr<MemoryStorage>(
        new MemoryStorage(
            std::move(db),
            std::move(recordRepo),
            std::move(evidenceRepo),
            std::move(entityLinkRepo),
            std::move(linkRepo),
            std::move(embeddingRepo),
            std::move(facade),
            std::move(retriever),
            std::move(embeddingService),
            embeddingClient));
}

} // namespace memory::sqlite
