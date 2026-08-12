#include "core/memory/RAG/MemoryFacade.h"
#include "core/memory/RAG/MemoryRecord.h"
#include "core/memory/RAG/MemoryTypes.h"
#include "core/memory/RAG/sqlite/SqliteDatabase.h"
#include "core/memory/RAG/sqlite/MigrationRunner.h"
#include "core/memory/RAG/sqlite/SqliteMemoryRecordRepository.h"
#include "core/memory/RAG/sqlite/SqliteMemoryEvidenceRepository.h"
#include "core/memory/RAG/sqlite/SqliteMemoryEntityLinkRepository.h"
#include "core/memory/RAG/sqlite/SqliteMemoryLinkRepository.h"
#include "core/memory/RAG/sqlite/Transaction.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <memory>

namespace mem = memory;
namespace sql = memory::sqlite;

// ===========================================================================
// Helpers
// ===========================================================================

static auto makeTimestamp() {
    return std::chrono::system_clock::now();
}

static std::string tempDbPath(const std::string& suffix) {
    auto path = std::filesystem::temp_directory_path()
        / ("facade_test_" + suffix + ".db");
    return path.string();
}

static void cleanupDb(const std::string& path) {
    std::filesystem::remove(path);
    std::filesystem::remove(path + "-wal");
    std::filesystem::remove(path + "-shm");
}

static mem::MemoryRecord makeRec(const std::string& id,
                                  const std::string& text = "test text") {
    auto now = makeTimestamp();
    auto res = mem::MemoryRecord::create(
        id, mem::MemoryKind::Fact,
        mem::MemoryOrigin::UserStatement, text,
        0.85f, 0.5f, mem::Sensitivity::Ordinary,
        mem::Visibility::OwnerOnly, "user-1",
        now, now, now,
        std::nullopt, "{}", 1);
    return res.value();
}

// Build a MemoryFacade with a real SQLite backend and a TransactionRunner.
static std::unique_ptr<mem::MemoryFacade> makeFacade(const std::string& dbPath,
                                                      mem::EmbeddingService* embSvc = nullptr) {
    sql::Database db(dbPath);
    auto migRes = sql::runMigrations(db);
    EXPECT_TRUE(migRes.ok) << migRes.errorMessage;

    auto recordRepo = std::make_unique<sql::SqliteMemoryRecordRepository>(db);
    auto evidenceRepo = std::make_unique<sql::SqliteMemoryEvidenceRepository>(db);
    auto entityLinkRepo = std::make_unique<sql::SqliteMemoryEntityLinkRepository>(db);
    auto linkRepo = std::make_unique<sql::SqliteMemoryLinkRepository>(db);

    auto txRunner = [&db](mem::TransactionCallback fn) -> mem::MemoryResult<void> {
        return sql::runInTransaction(db, std::move(fn));
    };

    return std::make_unique<mem::MemoryFacade>(
        *recordRepo, *evidenceRepo, *entityLinkRepo, *linkRepo,
        std::move(txRunner), embSvc);
}

// ===========================================================================
// createMemory
// ===========================================================================

TEST(MemoryFacadeCreate, CreateAndGet) {
    auto dbPath = tempDbPath("create-get");
    auto facade = makeFacade(dbPath);

    auto rec = makeRec("c1", "create and get");
    auto res = facade->createMemory(rec);
    ASSERT_TRUE(res.ok());

    auto found = facade->getMemory(mem::MemoryId{"c1"});
    ASSERT_TRUE(found.ok());
    ASSERT_TRUE(found.value().has_value());
    EXPECT_EQ(found.value()->text(), "create and get");

    cleanupDb(dbPath);
}

TEST(MemoryFacadeCreate, GetNotFoundReturnsNullopt) {
    auto dbPath = tempDbPath("get-notfound");
    auto facade = makeFacade(dbPath);

    auto found = facade->getMemory(mem::MemoryId{"nonexistent"});
    ASSERT_TRUE(found.ok());
    EXPECT_FALSE(found.value().has_value());

    cleanupDb(dbPath);
}

// ===========================================================================
// retractMemory
// ===========================================================================

TEST(MemoryFacadeRetract, RetractsActiveRecord) {
    auto dbPath = tempDbPath("retract-active");
    auto facade = makeFacade(dbPath);

    auto rec = makeRec("r1");
    ASSERT_TRUE(facade->createMemory(rec).ok());
    auto now = makeTimestamp();
    auto later = now + std::chrono::hours(1);

    auto res = facade->retractMemory(mem::MemoryId{"r1"}, later);
    ASSERT_TRUE(res.ok());

    auto found = facade->getMemory(mem::MemoryId{"r1"});
    ASSERT_TRUE(found.value().has_value());
    EXPECT_EQ(found.value()->status(), mem::MemoryStatus::Retracted);

    cleanupDb(dbPath);
}

TEST(MemoryFacadeRetract, RecordNotFound) {
    auto dbPath = tempDbPath("retract-notfound");
    auto facade = makeFacade(dbPath);
    auto now = makeTimestamp();

    auto res = facade->retractMemory(mem::MemoryId{"r-missing"}, now);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::NotFound);

    cleanupDb(dbPath);
}

TEST(MemoryFacadeRetract, RetractedRecordCannotBeRetractedAgain) {
    auto dbPath = tempDbPath("retract-retract");
    auto facade = makeFacade(dbPath);

    auto rec = makeRec("r1");
    ASSERT_TRUE(facade->createMemory(rec).ok());
    auto now = makeTimestamp();
    auto t1 = now + std::chrono::hours(1);
    auto t2 = now + std::chrono::hours(2);

    // First retract succeeds.
    ASSERT_TRUE(facade->retractMemory(mem::MemoryId{"r1"}, t1).ok());

    // Retracting again should fail (already Retracted, can't go to Retracted again via transitionTo).
    auto res = facade->retractMemory(mem::MemoryId{"r1"}, t2);
    ASSERT_FALSE(res.ok());

    cleanupDb(dbPath);
}

// ===========================================================================
// archiveMemory
// ===========================================================================

TEST(MemoryFacadeArchive, ArchivesActiveRecord) {
    auto dbPath = tempDbPath("archive-active");
    auto facade = makeFacade(dbPath);

    auto rec = makeRec("r1");
    ASSERT_TRUE(facade->createMemory(rec).ok());
    auto now = makeTimestamp();
    auto later = now + std::chrono::hours(1);

    auto res = facade->archiveMemory(mem::MemoryId{"r1"}, later);
    ASSERT_TRUE(res.ok());

    auto found = facade->getMemory(mem::MemoryId{"r1"});
    ASSERT_TRUE(found.value().has_value());
    EXPECT_EQ(found.value()->status(), mem::MemoryStatus::Archived);

    cleanupDb(dbPath);
}

TEST(MemoryFacadeArchive, RecordNotFound) {
    auto dbPath = tempDbPath("archive-notfound");
    auto facade = makeFacade(dbPath);
    auto now = makeTimestamp();

    auto res = facade->archiveMemory(mem::MemoryId{"r-missing"}, now);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::NotFound);

    cleanupDb(dbPath);
}

// ===========================================================================
// supersedeMemory
// ===========================================================================

TEST(MemoryFacadeSupersede, SupersedesActiveRecord) {
    auto dbPath = tempDbPath("supersede");
    auto facade = makeFacade(dbPath);

    auto oldRec = makeRec("old-1", "old text");
    ASSERT_TRUE(facade->createMemory(oldRec).ok());

    auto replacement = makeRec("new-1", "new text");
    auto now = makeTimestamp();
    auto later = now + std::chrono::hours(1);

    auto res = facade->supersedeMemory(replacement, mem::MemoryId{"old-1"}, later);
    ASSERT_TRUE(res.ok());

    // Old record is Superseded.
    auto foundOld = facade->getMemory(mem::MemoryId{"old-1"});
    ASSERT_TRUE(foundOld.value().has_value());
    EXPECT_EQ(foundOld.value()->status(), mem::MemoryStatus::Superseded);

    // New record is Active.
    auto foundNew = facade->getMemory(mem::MemoryId{"new-1"});
    ASSERT_TRUE(foundNew.value().has_value());
    EXPECT_EQ(foundNew.value()->status(), mem::MemoryStatus::Active);
    EXPECT_EQ(foundNew.value()->text(), "new text");

    cleanupDb(dbPath);
}

TEST(MemoryFacadeSupersede, OldRecordNotActive) {
    auto dbPath = tempDbPath("supersede-notactive");
    auto facade = makeFacade(dbPath);

    auto oldRec = makeRec("old-1");
    ASSERT_TRUE(facade->createMemory(oldRec).ok());

    auto now = makeTimestamp();
    auto later = now + std::chrono::hours(1);

    // Retract the old record first.
    facade->retractMemory(mem::MemoryId{"old-1"}, later);

    auto replacement = makeRec("new-1", "new text");
    auto later2 = now + std::chrono::hours(2);
    auto res = facade->supersedeMemory(replacement, mem::MemoryId{"old-1"}, later2);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::Conflict);

    cleanupDb(dbPath);
}

TEST(MemoryFacadeSupersede, ReplacementSameIdRejected) {
    auto dbPath = tempDbPath("supersede-sameid");
    auto facade = makeFacade(dbPath);

    auto oldRec = makeRec("same-1");
    ASSERT_TRUE(facade->createMemory(oldRec).ok());

    auto now = makeTimestamp();
    auto later = now + std::chrono::hours(1);

    auto res = facade->supersedeMemory(oldRec, mem::MemoryId{"same-1"}, later);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidArgument);

    cleanupDb(dbPath);
}

TEST(MemoryFacadeSupersede, ReplacedRecordNotFound) {
    auto dbPath = tempDbPath("supersede-notfound");
    auto facade = makeFacade(dbPath);

    auto replacement = makeRec("new-1");
    auto now = makeTimestamp();
    auto later = now + std::chrono::hours(1);

    auto res = facade->supersedeMemory(replacement, mem::MemoryId{"missing"}, later);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::NotFound);

    cleanupDb(dbPath);
}

TEST(MemoryFacadeSupersede, InvalidTransitionRejected) {
    // Create a record that is already Archived — cannot transition to Superseded.
    auto dbPath = tempDbPath("supersede-invalid");
    auto facade = makeFacade(dbPath);

    auto oldRec = makeRec("old-1");
    ASSERT_TRUE(facade->createMemory(oldRec).ok());

    auto now = makeTimestamp();
    auto t1 = now + std::chrono::hours(1);
    auto t2 = now + std::chrono::hours(2);

    // Archive the old record first.
    facade->archiveMemory(mem::MemoryId{"old-1"}, t1);

    auto replacement = makeRec("new-1");
    auto res = facade->supersedeMemory(replacement, mem::MemoryId{"old-1"}, t2);
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::InvalidStatusTransition);

    cleanupDb(dbPath);
}

// ===========================================================================
// addEvidence
// ===========================================================================

TEST(MemoryFacadeEvidence, AddEvidence) {
    auto dbPath = tempDbPath("evidence");
    auto facade = makeFacade(dbPath);

    auto rec = makeRec("e1");
    ASSERT_TRUE(facade->createMemory(rec).ok());

    auto now = makeTimestamp();
    mem::MemoryEvidence evi{
        mem::EvidenceId{"evi-1"}, mem::MemoryId{"e1"},
        mem::EvidenceType::Message, mem::ExternalRef{"chat:user-1"},
        std::nullopt, now};
    auto res = facade->addEvidence(evi);
    ASSERT_TRUE(res.ok());

    cleanupDb(dbPath);
}

// ===========================================================================
// linkEntity
// ===========================================================================

TEST(MemoryFacadeLinkEntity, LinkEntity) {
    auto dbPath = tempDbPath("entitylink");
    auto facade = makeFacade(dbPath);

    auto rec = makeRec("el1");
    ASSERT_TRUE(facade->createMemory(rec).ok());

    mem::MemoryEntityLink link{
        mem::MemoryId{"el1"}, mem::EntityId{"ent-1"},
        mem::EntityRole::Subject};
    auto res = facade->linkEntity(link);
    ASSERT_TRUE(res.ok());

    cleanupDb(dbPath);
}

// ===========================================================================
// linkMemories
// ===========================================================================

TEST(MemoryFacadeLinkMemories, LinkMemories) {
    auto dbPath = tempDbPath("memlinks");
    auto facade = makeFacade(dbPath);

    auto rec1 = makeRec("ml1");
    auto rec2 = makeRec("ml2");
    ASSERT_TRUE(facade->createMemory(rec1).ok());
    ASSERT_TRUE(facade->createMemory(rec2).ok());

    auto linkRes = mem::MemoryLink::create(
        mem::MemoryId{"ml1"}, mem::MemoryId{"ml2"},
        mem::MemoryLinkType::Supports);
    ASSERT_TRUE(linkRes.ok());
    auto res = facade->linkMemories(linkRes.value());
    ASSERT_TRUE(res.ok());

    cleanupDb(dbPath);
}

// ===========================================================================
// createMemory without EmbeddingService
// ===========================================================================

TEST(MemoryFacadeCreateNoEmbedding, NoEmbeddingService) {
    auto dbPath = tempDbPath("no-emb");
    auto facade = makeFacade(dbPath, nullptr);

    auto rec = makeRec("ne1");
    auto res = facade->createMemory(rec);
    ASSERT_TRUE(res.ok());

    auto found = facade->getMemory(mem::MemoryId{"ne1"});
    ASSERT_TRUE(found.value().has_value());

    cleanupDb(dbPath);
}
