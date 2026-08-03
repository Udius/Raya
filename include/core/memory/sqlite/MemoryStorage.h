#pragma once

#include "core/memory/IMemoryRetriever.h"
#include "core/memory/MemoryFacade.h"
#include "core/memory/MemoryTypes.h"
#include "core/memory/sqlite/SqliteDatabase.h"
#include "core/memory/sqlite/SqliteMemoryEntityLinkRepository.h"
#include "core/memory/sqlite/SqliteMemoryEvidenceRepository.h"
#include "core/memory/sqlite/SqliteMemoryLinkRepository.h"
#include "core/memory/sqlite/SqliteMemoryRecordRepository.h"
#include "core/memory/sqlite/SqliteMemoryRetriever.h"

#include <memory>
#include <string>

namespace memory::sqlite {

// Composition root for the Memory SQLite storage stack.
//
// Owns, in correct lifetime order:
//   1. the Database connection,
//   2. the four SQLite repositories (which hold a reference to the Database),
//   3. the MemoryFacade (which holds references to the repositories).
//
// The connection therefore outlives the repositories and the facade. All
// repositories share the same connection, so transactions issued via
// database() cover operations performed through the facade.
//
// Construction is performed by open(), which:
//   - creates the parent directory of the database file if needed;
//   - opens the SQLite database (no implicit in-memory fallback);
//   - applies pending migrations;
//   - wires the repositories and facade.
//
// On any failure open() returns a MemoryError and leaves no partially
// constructed stack.
class MemoryStorage {
public:
    // Opens the database at `dbPath`, runs migrations and builds the stack.
    // Returns a fully wired MemoryStorage, or a MemoryError on failure.
    static MemoryResult<std::unique_ptr<MemoryStorage>>
    open(const std::string& dbPath);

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
                  std::unique_ptr<memory::MemoryFacade> facade,
                  std::unique_ptr<SqliteMemoryRetriever> retriever);

    // Order matters: db_ must be declared first (destroyed last) so that the
    // connection outlives the repositories, the facade and the retriever.
    std::unique_ptr<Database> db_;
    std::unique_ptr<SqliteMemoryRecordRepository> recordRepo_;
    std::unique_ptr<SqliteMemoryEvidenceRepository> evidenceRepo_;
    std::unique_ptr<SqliteMemoryEntityLinkRepository> entityLinkRepo_;
    std::unique_ptr<SqliteMemoryLinkRepository> linkRepo_;
    std::unique_ptr<memory::MemoryFacade> facade_;
    std::unique_ptr<SqliteMemoryRetriever> retriever_;
};

} // namespace memory::sqlite
