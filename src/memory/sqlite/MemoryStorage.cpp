#include "core/memory/sqlite/MemoryStorage.h"

#include "core/memory/sqlite/MigrationRunner.h"
#include "core/memory/sqlite/SqliteMemoryRetriever.h"
#include "core/memory/sqlite/Transaction.h"

#include <filesystem>
#include <system_error>

namespace memory::sqlite {

MemoryStorage::MemoryStorage(std::unique_ptr<Database> db,
                             std::unique_ptr<SqliteMemoryRecordRepository> recordRepo,
                             std::unique_ptr<SqliteMemoryEvidenceRepository> evidenceRepo,
                             std::unique_ptr<SqliteMemoryEntityLinkRepository> entityLinkRepo,
                             std::unique_ptr<SqliteMemoryLinkRepository> linkRepo,
                             std::unique_ptr<memory::MemoryFacade> facade,
                             std::unique_ptr<SqliteMemoryRetriever> retriever)
    : db_(std::move(db))
    , recordRepo_(std::move(recordRepo))
    , evidenceRepo_(std::move(evidenceRepo))
    , entityLinkRepo_(std::move(entityLinkRepo))
    , linkRepo_(std::move(linkRepo))
    , facade_(std::move(facade))
    , retriever_(std::move(retriever)) {}

MemoryStorage::~MemoryStorage() = default;

MemoryResult<std::unique_ptr<MemoryStorage>>
MemoryStorage::open(const std::string& dbPath) {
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

    auto facade = std::make_unique<memory::MemoryFacade>(
        *recordRepo, *evidenceRepo, *entityLinkRepo, *linkRepo,
        // Transaction runner: все составные операции фасада выполняются
        // в одной транзакции.
        [db = db.get()](memory::TransactionCallback fn) {
            return memory::sqlite::runInTransaction(*db, std::move(fn));
        });

    auto retriever = std::make_unique<SqliteMemoryRetriever>(*db);

    return std::unique_ptr<MemoryStorage>(
        new MemoryStorage(std::move(db), std::move(recordRepo),
                          std::move(evidenceRepo), std::move(entityLinkRepo),
                          std::move(linkRepo), std::move(facade),
                          std::move(retriever)));
}

} // namespace memory::sqlite
