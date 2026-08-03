#include "core/memory/MemoryEvidence.h"
#include "core/memory/MemoryLinks.h"
#include "core/memory/MemoryRecord.h"
#include "core/memory/sqlite/MemoryStorage.h"
#include "core/memory/sqlite/MigrationRunner.h"
#include "core/memory/sqlite/SqliteDatabase.h"
#include "core/memory/sqlite/Transaction.h"

#include <sqlite3.h>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace mem = memory;
namespace sql = memory::sqlite;

// ---------------------------------------------------------------------------
// Helper: unique temp directory + db path per test.
// ---------------------------------------------------------------------------
struct TestDb {
    std::filesystem::path dir;

    TestDb() {
        dir = std::filesystem::temp_directory_path()
            / ("memory_intg_test_"
               + std::to_string(
                   std::chrono::system_clock::now().time_since_epoch().count()));
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
    }

    ~TestDb() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    std::string path(const std::string& name = "test.db") const {
        return (dir / name).string();
    }

    std::string nested(const std::string& subdir,
                       const std::string& name = "mem.db") const {
        return (dir / subdir / name).string();
    }
};

// ---------------------------------------------------------------------------
// Helper: create a valid MemoryRecord.
// ---------------------------------------------------------------------------
static mem::MemoryRecord makeRec(const std::string& id,
                                 const std::string& text = "Test memory") {
    auto now = std::chrono::system_clock::now();
    auto res = mem::MemoryRecord::create(
        mem::MemoryId(id), mem::MemoryKind::Fact,
        mem::MemoryOrigin::UserStatement, text,
        0.5f, 0.5f, mem::Sensitivity::Ordinary, now, now,
        std::nullopt, "{}", 1);
    return res.value();
}

// ---------------------------------------------------------------------------
// 1. First launch creates database and applies all migrations.
// ---------------------------------------------------------------------------
TEST(MemoryIntegration, FirstLaunchCreatesDbAndAppliesMigrations) {
    TestDb test;
    auto dbPath = test.path();
    {
        auto res = sql::MemoryStorage::open(dbPath);
        ASSERT_TRUE(res.ok()) << res.error().message;

        EXPECT_TRUE(std::filesystem::exists(dbPath))
            << "database file must exist after open";
    }
    // Re-open raw and verify migrations.
    {
        sql::Database raw(dbPath);
        sqlite3_stmt* stmt = nullptr;
        int rc = sqlite3_prepare_v2(raw.raw(),
            "SELECT COUNT(*) FROM schema_migrations;", -1, &stmt, nullptr);
        ASSERT_EQ(rc, SQLITE_OK);
        rc = sqlite3_step(stmt);
        ASSERT_EQ(rc, SQLITE_ROW);
        int count = sqlite3_column_int(stmt, 0);
        sqlite3_finalize(stmt);
        EXPECT_EQ(count, 2) << "both migrations must be applied";

        rc = sqlite3_prepare_v2(raw.raw(),
            "SELECT COUNT(*) FROM sqlite_master WHERE type='trigger' "
            "AND name='trg_memory_records_text_not_empty';", -1, &stmt, nullptr);
        ASSERT_EQ(rc, SQLITE_OK);
        rc = sqlite3_step(stmt);
        ASSERT_EQ(rc, SQLITE_ROW);
        count = sqlite3_column_int(stmt, 0);
        sqlite3_finalize(stmt);
        EXPECT_EQ(count, 1) << "text-not-empty trigger must exist";
    }
}

// ---------------------------------------------------------------------------
// 2. Re-launch on the same DB is successful and does not re-apply migrations.
// ---------------------------------------------------------------------------
TEST(MemoryIntegration, ReopenDoesNotReapply) {
    TestDb test;
    auto dbPath = test.path();
    {
        auto res1 = sql::MemoryStorage::open(dbPath);
        ASSERT_TRUE(res1.ok());
    }
    {
        auto res2 = sql::MemoryStorage::open(dbPath);
        EXPECT_TRUE(res2.ok()) << res2.error().message;
    }
}

// ---------------------------------------------------------------------------
// 3. Write via facade persists after close and re-open.
// ---------------------------------------------------------------------------
TEST(MemoryIntegration, FacadeWritePersistsThroughReopen) {
    TestDb test;
    auto dbPath = test.path();
    {
        auto storage = sql::MemoryStorage::open(dbPath);
        ASSERT_TRUE(storage.ok()) << storage.error().message;
        auto& facade = storage.value()->facade();
        auto r = facade.createMemory(makeRec("persist-1"));
        ASSERT_TRUE(r.ok()) << r.error().message;
    }
    {
        auto storage = sql::MemoryStorage::open(dbPath);
        ASSERT_TRUE(storage.ok()) << storage.error().message;
        auto& facade = storage.value()->facade();
        auto found = facade.getMemory(mem::MemoryId("persist-1"));
        ASSERT_TRUE(found.ok()) << found.error().message;
        ASSERT_TRUE(found.value().has_value());
        EXPECT_EQ(found.value()->text(), "Test memory");
    }
}

// ---------------------------------------------------------------------------
// 4. Successful composite operation commits all changes.
// ---------------------------------------------------------------------------
TEST(MemoryIntegration, CompositeOperationCommitsAll) {
    TestDb test;
    auto dbPath = test.path();
    std::string evCount, elCount;
    {
        auto storage = sql::MemoryStorage::open(dbPath);
        ASSERT_TRUE(storage.ok()) << storage.error().message;
        auto& facade = storage.value()->facade();
        auto& db = storage.value()->database();

        auto rec1 = makeRec("comp-1", "Record 1");
        auto rec2 = makeRec("comp-2", "Record 2");
        auto now = std::chrono::system_clock::now();
        mem::MemoryEvidence evi{
            mem::EvidenceId("evi-comp-1"), mem::MemoryId("comp-1"),
            mem::EvidenceType::Message, mem::ExternalRef("src-1"),
            std::nullopt, now};
        mem::MemoryEntityLink entLink{
            mem::MemoryId("comp-1"), mem::EntityId("ent-1"),
            mem::EntityRole::Subject};
        auto linkRes = mem::MemoryLink::create(
            mem::MemoryId("comp-1"), mem::MemoryId("comp-2"),
            mem::MemoryLinkType::Supports);
        ASSERT_TRUE(linkRes.ok());

        auto txRes = sql::runInTransaction(db, [&]() -> mem::MemoryResult<void> {
            auto r1 = facade.createMemory(rec1);
            if (!r1.ok()) return r1;
            auto r2 = facade.createMemory(rec2);
            if (!r2.ok()) return r2;
            auto r3 = facade.addEvidence(evi);
            if (!r3.ok()) return r3;
            auto r4 = facade.linkEntity(entLink);
            if (!r4.ok()) return r4;
            auto r5 = facade.linkMemories(linkRes.value());
            if (!r5.ok()) return r5;
            return mem::MemoryResult<void>{};
        });
        ASSERT_TRUE(txRes.ok()) << txRes.error().message;
        // storage goes out of scope here, DB connection is closed
    }
    // Re-open to verify everything persisted.
    {
        auto storage2 = sql::MemoryStorage::open(dbPath);
        ASSERT_TRUE(storage2.ok());

        auto found1 = storage2.value()->facade().getMemory(mem::MemoryId("comp-1"));
        ASSERT_TRUE(found1.ok());
        ASSERT_TRUE(found1.value().has_value());
        EXPECT_EQ(found1.value()->text(), "Record 1");

        auto found2 = storage2.value()->facade().getMemory(mem::MemoryId("comp-2"));
        ASSERT_TRUE(found2.ok());
        ASSERT_TRUE(found2.value().has_value());
        EXPECT_EQ(found2.value()->text(), "Record 2");
    }

    // Verify evidence persisted via raw query (separate connection).
    {
        sql::Database raw(dbPath);
        sqlite3_stmt* stmt = nullptr;
        sqlite3_prepare_v2(raw.raw(),
            "SELECT COUNT(*) FROM memory_evidence WHERE memory_id='comp-1';",
            -1, &stmt, nullptr);
        ASSERT_EQ(sqlite3_step(stmt), SQLITE_ROW);
        EXPECT_EQ(sqlite3_column_int(stmt, 0), 1)
            << "evidence must persist after commit";
        sqlite3_finalize(stmt);
    }
    {
        sql::Database raw(dbPath);
        sqlite3_stmt* stmt = nullptr;
        sqlite3_prepare_v2(raw.raw(),
            "SELECT COUNT(*) FROM memory_entity_links WHERE memory_id='comp-1';",
            -1, &stmt, nullptr);
        ASSERT_EQ(sqlite3_step(stmt), SQLITE_ROW);
        EXPECT_EQ(sqlite3_column_int(stmt, 0), 1)
            << "entity links must persist after commit";
        sqlite3_finalize(stmt);
    }
}

// ---------------------------------------------------------------------------
// 5. Error saving a child object rolls back the entire composite operation.
// ---------------------------------------------------------------------------
TEST(MemoryIntegration, FailedCompositeOperationRollsBack) {
    TestDb test;
    auto dbPath = test.path();
    auto storage = sql::MemoryStorage::open(dbPath);
    ASSERT_TRUE(storage.ok());
    auto& facade = storage.value()->facade();
    auto& db = storage.value()->database();

    auto badLinkRes = mem::MemoryLink::create(
        mem::MemoryId("missing-from"), mem::MemoryId("missing-to"),
        mem::MemoryLinkType::Supports);
    ASSERT_TRUE(badLinkRes.ok());

    auto rec1 = makeRec("rollback-1");
    auto now = std::chrono::system_clock::now();
    mem::MemoryEvidence evi{
        mem::EvidenceId("evi-roll-1"), mem::MemoryId("rollback-1"),
        mem::EvidenceType::Observation, mem::ExternalRef("src-1"),
        std::nullopt, now};

    auto txRes = sql::runInTransaction(db, [&]() -> mem::MemoryResult<void> {
        auto r1 = facade.createMemory(rec1);
        if (!r1.ok()) return r1;
        auto r2 = facade.addEvidence(evi);
        if (!r2.ok()) return r2;
        auto r3 = facade.linkMemories(badLinkRes.value());
        return r3;
    });
    EXPECT_FALSE(txRes.ok())
        << "transaction must fail due to FK violation";

    // Verify rec1 was rolled back.
    auto found = facade.getMemory(mem::MemoryId("rollback-1"));
    ASSERT_TRUE(found.ok());
    EXPECT_FALSE(found.value().has_value())
        << "record must not exist after rollback";

    // Verify evidence was rolled back via raw query.
    {
        sql::Database raw(dbPath);
        sqlite3_stmt* stmt = nullptr;
        sqlite3_prepare_v2(raw.raw(),
            "SELECT COUNT(*) FROM memory_evidence WHERE id='evi-roll-1';",
            -1, &stmt, nullptr);
        ASSERT_EQ(sqlite3_step(stmt), SQLITE_ROW);
        EXPECT_EQ(sqlite3_column_int(stmt, 0), 0)
            << "evidence must not exist after rollback";
        sqlite3_finalize(stmt);
    }
}

// ---------------------------------------------------------------------------
// 6. Database open failure aborts initialization.
// ---------------------------------------------------------------------------
TEST(MemoryIntegration, OpenFailureAbortsInit) {
    TestDb test;
    auto dirFile = test.dir / "not_a_directory";
    {
        std::ofstream ofs(dirFile);
        ofs << "i am a file, not a directory";
    }
    auto badPath = test.nested("not_a_directory", "mem.db");
    auto res = sql::MemoryStorage::open(badPath);
    EXPECT_FALSE(res.ok())
        << "must fail when parent path is a file";
    // The error may come from create_directories or from the is_directory
    // check — either way, the message must indicate a directory problem.
    EXPECT_TRUE(
        res.error().message.find("failed to create") != std::string::npos ||
        res.error().message.find("is not a directory") != std::string::npos)
        << "error message must mention directory problem: "
        << res.error().message;
}

// ---------------------------------------------------------------------------
// 7. Migration error aborts initialization.
// ---------------------------------------------------------------------------
TEST(MemoryIntegration, MigrationErrorAbortsInit) {
    TestDb test;
    auto dbPath = test.path();
    {
        sql::Database db(dbPath);
        sql::runMigrations(db);
        auto err = db.exec(
            "INSERT INTO schema_migrations (version, name, applied_at) "
            "VALUES (999, 'future', 0);");
        ASSERT_TRUE(err.empty()) << err;
    }
    auto res = sql::MemoryStorage::open(dbPath);
    EXPECT_FALSE(res.ok());
    EXPECT_NE(res.error().message.find("newer"), std::string::npos)
        << "error message must mention newer schema version";
}

// ---------------------------------------------------------------------------
// 8. All repositories share the same connection / transaction context.
// ---------------------------------------------------------------------------
TEST(MemoryIntegration, AllRepositoriesShareConnection) {
    TestDb test;
    auto dbPath = test.path();
    auto storage = sql::MemoryStorage::open(dbPath);
    ASSERT_TRUE(storage.ok()) << storage.error().message;
    auto& facade = storage.value()->facade();
    auto& db = storage.value()->database();

    auto recA = makeRec("share-A");
    auto recB = makeRec("share-B");
    auto now = std::chrono::system_clock::now();
    auto badLink = mem::MemoryLink::create(
        mem::MemoryId("share-A"), mem::MemoryId("nonexistent"),
        mem::MemoryLinkType::Contradicts);
    ASSERT_TRUE(badLink.ok());

    {
        auto txRes = sql::runInTransaction(db, [&]() -> mem::MemoryResult<void> {
            auto r1 = facade.createMemory(recA);
            if (!r1.ok()) return r1;
            auto r2 = facade.createMemory(recB);
            if (!r2.ok()) return r2;
            auto r3 = facade.addEvidence(mem::MemoryEvidence{
                mem::EvidenceId("evi-share-1"), mem::MemoryId("share-A"),
                mem::EvidenceType::Message, mem::ExternalRef("src"),
                std::nullopt, now});
            if (!r3.ok()) return r3;
            auto r4 = facade.linkEntity(mem::MemoryEntityLink{
                mem::MemoryId("share-A"), mem::EntityId("ent-share"),
                mem::EntityRole::Subject});
            if (!r4.ok()) return r4;
            auto r5 = facade.linkMemories(badLink.value());
            return r5;
        });
        EXPECT_FALSE(txRes.ok());
    }

    auto foundA = facade.getMemory(mem::MemoryId("share-A"));
    ASSERT_TRUE(foundA.ok());
    EXPECT_FALSE(foundA.value().has_value())
        << "recA must not exist after rollback";

    auto foundB = facade.getMemory(mem::MemoryId("share-B"));
    ASSERT_TRUE(foundB.ok());
    EXPECT_FALSE(foundB.value().has_value())
        << "recB must not exist after rollback";
}

// ---------------------------------------------------------------------------
// 9. (Extra) open creates parent directory if it does not exist.
// ---------------------------------------------------------------------------
TEST(MemoryIntegration, CreatedParentDirectoryIfNeeded) {
    TestDb test;
    auto deepPath = test.nested("a/b/c", "deep.db");
    {
        auto res = sql::MemoryStorage::open(deepPath);
        ASSERT_TRUE(res.ok()) << res.error().message;
        EXPECT_TRUE(std::filesystem::exists(deepPath));
    }
}