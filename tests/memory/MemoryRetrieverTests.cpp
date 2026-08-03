#include "core/memory/IMemoryRetriever.h"
#include "core/memory/MemoryRecord.h"
#include "core/memory/sqlite/MemoryStorage.h"
#include "core/memory/sqlite/MigrationRunner.h"
#include "core/memory/sqlite/SqliteDatabase.h"
#include "core/memory/sqlite/SqliteMemoryRecordRepository.h"
#include "core/memory/sqlite/SqliteMemoryRetriever.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <sqlite3.h>

namespace mem = memory;
namespace sql = memory::sqlite;

// ---------------------------------------------------------------------------
// Helper: unique temp directory per test.
// ---------------------------------------------------------------------------
struct RetrieverTestDb {
    std::filesystem::path dir;

    RetrieverTestDb() {
        dir = std::filesystem::temp_directory_path()
            / ("memory_retriever_test_"
               + std::to_string(
                   std::chrono::system_clock::now().time_since_epoch().count()));
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
    }

    ~RetrieverTestDb() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    std::string path() const {
        return (dir / "test.db").string();
    }
};

// ---------------------------------------------------------------------------
// Helper: create a valid MemoryRecord.
// ---------------------------------------------------------------------------
static mem::MemoryRecord makeRec(const std::string& id,
                                  const std::string& text) {
    auto now = std::chrono::system_clock::now();
    auto res = mem::MemoryRecord::create(
        mem::MemoryId(id), mem::MemoryKind::Fact,
        mem::MemoryOrigin::UserStatement, text,
        0.85f, 0.5f, mem::Sensitivity::Ordinary, now, now,
        std::nullopt, "{}", 1);
    return res.value();
}

// ===========================================================================
// Retrieval tests
// ===========================================================================

class MemoryRetrieverTest : public ::testing::Test {
protected:
    RetrieverTestDb testDb_;

    // Opens a fresh MemoryStorage and returns it.
    std::unique_ptr<sql::MemoryStorage> openStorage() {
        auto res = sql::MemoryStorage::open(testDb_.path());
        if (!res.ok()) return nullptr;
        return std::move(res.value());
    }

    void createRecord(sql::MemoryStorage& storage,
                      const std::string& id,
                      const std::string& text) {
        auto r = makeRec(id, text);
        auto res = storage.facade().createMemory(r);
        ASSERT_TRUE(res.ok()) << res.error().message;
    }

    mem::MemoryContext doRetrieve(sql::MemoryStorage& storage,
                                  const std::string& query,
                                  int maxResults = 5,
                                  int maxChars = 4000) {
        auto& r = storage.retriever();
        auto res = r.retrieve(query, maxResults, maxChars);
        EXPECT_TRUE(res.ok()) << res.error().message;
        return res.ok() ? std::move(res.value()) : mem::MemoryContext{};
    }
};

// ---------------------------------------------------------------------------
// Active relevant record is found.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, ActiveRelevantRecordFound) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "The cat sits on the mat");
    auto ctx = doRetrieve(*storage, "cat mat");
    ASSERT_EQ(ctx.items.size(), 1u);
    EXPECT_EQ(ctx.items[0].text, "The cat sits on the mat");
}

// ---------------------------------------------------------------------------
// Inactive record is not returned.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, InactiveRecordNotReturned) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "The cat sits on the mat");
    auto now = std::chrono::system_clock::now();
    auto retractRes = storage->facade().retractMemory(
        mem::MemoryId("rec-1"), now);
    ASSERT_TRUE(retractRes.ok()) << retractRes.error().message;

    auto ctx = doRetrieve(*storage, "cat mat");
    EXPECT_TRUE(ctx.items.empty());
}

// ---------------------------------------------------------------------------
// Superseded record is not returned, but replacement is.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, SupersededRecordNotReturnedReplacementIs) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "old-1", "The cat sits on the mat");
    auto now = std::chrono::system_clock::now();
    auto replacement = makeRec("new-1", "The cat sits on the rug");
    auto supersedeRes = storage->facade().supersedeMemory(
        replacement, mem::MemoryId("old-1"), now);
    ASSERT_TRUE(supersedeRes.ok()) << supersedeRes.error().message;

    auto ctx = doRetrieve(*storage, "cat");
    ASSERT_EQ(ctx.items.size(), 1u);
    EXPECT_EQ(ctx.items[0].text, "The cat sits on the rug");
}

// ---------------------------------------------------------------------------
// Irrelevant record is not returned.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, IrrelevantRecordNotReturned) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "The cat sits on the mat");
    auto ctx = doRetrieve(*storage, "quantum physics");
    EXPECT_TRUE(ctx.items.empty());
}

// ---------------------------------------------------------------------------
// Empty query returns empty result.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, EmptyQueryReturnsEmpty) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "The cat sits on the mat");
    auto ctx = doRetrieve(*storage, "");
    EXPECT_TRUE(ctx.items.empty());
}

// ---------------------------------------------------------------------------
// Whitespace-only query returns empty result.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, WhitespaceQueryReturnsEmpty) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "The cat sits on the mat");
    auto ctx = doRetrieve(*storage, "   	\n  ");
    EXPECT_TRUE(ctx.items.empty());
}

// ---------------------------------------------------------------------------
// Results are not duplicated.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, ResultsNotDuplicated) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "cat cat cat mat mat mat");
    auto ctx = doRetrieve(*storage, "cat");
    EXPECT_EQ(ctx.items.size(), 1u);
}

// ---------------------------------------------------------------------------
// max_results is respected.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, MaxResultsRespected) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "cat on the mat");
    createRecord(*storage, "rec-2", "cat on the rug");
    createRecord(*storage, "rec-3", "cat on the chair");
    auto ctx = doRetrieve(*storage, "cat", 2, 4000);
    EXPECT_EQ(ctx.items.size(), 2u);
}

// ---------------------------------------------------------------------------
// max_context_chars budget is now enforced by LLMMessageHandler, not by the
// retriever. The retriever returns all items up to maxResults.
// This test documents that the retriever does NOT truncate by char budget.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, RetrieverDoesNotImposeCharBudget) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "cat on the mat in the house");
    // Even with budget=5, the retriever returns the item (budget is
    // enforced by the handler on the serialized message).
    auto ctx = doRetrieve(*storage, "cat", 5, 5);
    ASSERT_EQ(ctx.items.size(), 1u);
    EXPECT_FALSE(ctx.truncated);
}

// ---------------------------------------------------------------------------
// Deterministic ordering for same relevance.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, DeterministicOrdering) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-a", "cat on the mat");
    createRecord(*storage, "rec-b", "cat on the mat");

    auto ctx1 = doRetrieve(*storage, "cat");
    ASSERT_EQ(ctx1.items.size(), 2u);

    auto ctx2 = doRetrieve(*storage, "cat");
    ASSERT_EQ(ctx2.items.size(), 2u);

    EXPECT_EQ(ctx1.items[0].text, ctx2.items[0].text);
    EXPECT_EQ(ctx1.items[1].text, ctx2.items[1].text);
}

// ---------------------------------------------------------------------------
// Equal BM25 rank is broken by rowid (insertion order).
// Records have the SAME BM25 rank (same term frequency, same doc length)
// but DIFFERENT text content — so permutations are detectable.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, EqualRankTiedByRowid) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);

    // Each record has exactly 2 words, 1 occurrence of "cat".
    // BM25 rank depends on term frequency and doc length, so all 3
    // records get the same rank. The texts differ, so we can detect
    // any permutation.
    createRecord(*storage, "rec-alpha", "cat alpha");
    createRecord(*storage, "rec-beta",  "cat beta");
    createRecord(*storage, "rec-gamma", "cat gamma");

    // Run 10 times — order must be identical every time.
    std::vector<std::string> firstOrder;
    for (int run = 0; run < 10; ++run) {
        auto ctx = doRetrieve(*storage, "cat", 5, 4000);
        ASSERT_EQ(ctx.items.size(), 3u);

        std::vector<std::string> order;
        order.reserve(3);
        for (const auto& item : ctx.items) {
            order.push_back(item.text);
        }

        if (run == 0) {
            firstOrder = std::move(order);
        } else {
            EXPECT_EQ(order, firstOrder)
                << "run " << run << ": order diverged from run 0";
        }
    }

    // Verify the order matches ORDER BY rank, r.rowid (insertion order).
    ASSERT_EQ(firstOrder.size(), 3u);
    EXPECT_EQ(firstOrder[0], "cat alpha");
    EXPECT_EQ(firstOrder[1], "cat beta");
    EXPECT_EQ(firstOrder[2], "cat gamma");
}

// ---------------------------------------------------------------------------
// Deterministic ordering persists after close and reopen.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, DeterministicOrderAfterReopen) {
    // First session: create records and capture order.
    std::vector<std::string> firstOrder;
    {
        auto storage = openStorage();
        ASSERT_NE(storage, nullptr);
        createRecord(*storage, "rec-alpha", "cat alpha");
        createRecord(*storage, "rec-beta",  "cat beta");
        createRecord(*storage, "rec-gamma", "cat gamma");

        auto ctx = doRetrieve(*storage, "cat", 5, 4000);
        ASSERT_EQ(ctx.items.size(), 3u);
        for (const auto& item : ctx.items) {
            firstOrder.push_back(item.text);
        }
    }

    // Second session: reopen the same database and check order.
    {
        auto storage = openStorage();
        ASSERT_NE(storage, nullptr);

        auto ctx = doRetrieve(*storage, "cat", 5, 4000);
        ASSERT_EQ(ctx.items.size(), 3u);

        std::vector<std::string> secondOrder;
        for (const auto& item : ctx.items) {
            secondOrder.push_back(item.text);
        }

        EXPECT_EQ(secondOrder, firstOrder)
            << "order changed after reopen";
    }
}

// ---------------------------------------------------------------------------
// Russian text is found (case-insensitive, exact word match).
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, RussianTextFound) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-ru-1", "Кот сидит на коврике");
    // "кот" matches "Кот" (case-insensitive), "коврике" matches "коврике".
    auto ctx = doRetrieve(*storage, "кот коврике");
    ASSERT_EQ(ctx.items.size(), 1u);
    EXPECT_EQ(ctx.items[0].text, "Кот сидит на коврике");
}

// ---------------------------------------------------------------------------
// Quotes, brackets, dashes, FTS operators in query don't cause errors.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, SpecialCharsInQuerySafe) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "The cat sits on the mat");

    for (const auto& query : {
        "cat \"quote\"",
        "cat (bracket)",
        "cat - dash",
        "cat AND mat",
        "cat OR dog",
        "cat NOT dog",
        "cat*",
        "\"cat mat\"",
        "cat (mat OR rug)",
        "col:value",
        "NEAR(cat, mat)",
    }) {
        auto ctx = doRetrieve(*storage, query);
        EXPECT_TRUE(ctx.items.empty() || ctx.items.size() == 1u)
            << "query '" << query << "' produced unexpected result";
    }
}

// ---------------------------------------------------------------------------
// FTS syntax in query is treated as phrase, not as FTS operators.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, FtsSyntaxTreatedAsPhrase) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "cat AND dog");
    createRecord(*storage, "rec-2", "cat on the mat");

    // "cat AND dog" should match the record containing that exact phrase.
    auto ctx = doRetrieve(*storage, "cat AND dog");
    ASSERT_EQ(ctx.items.size(), 1u);
    EXPECT_EQ(ctx.items[0].text, "cat AND dog");
}

// ---------------------------------------------------------------------------
// Pre-migration records are indexed.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, PreMigrationRecordsIndexed) {
    // Create a database with only migrations 1 and 2 (no FTS).
    {
        sql::Database db(testDb_.path());
        sql::runMigrations(db);
        sql::SqliteMemoryRecordRepository repo(db);
        auto rec = makeRec("pre-mig-1", "pre-migration cat record");
        ASSERT_TRUE(repo.save(rec).ok());
    }

    // Now open with MemoryStorage (which runs migration 3).
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    auto ctx = doRetrieve(*storage, "cat");
    ASSERT_EQ(ctx.items.size(), 1u);
    EXPECT_EQ(ctx.items[0].text, "pre-migration cat record");
}

// ---------------------------------------------------------------------------
// New records are indexed.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, NewRecordsIndexed) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "fresh cat record");
    auto ctx = doRetrieve(*storage, "fresh cat");
    ASSERT_EQ(ctx.items.size(), 1u);
}

// ---------------------------------------------------------------------------
// Text update is reflected in search.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, TextUpdateReflectedInSearch) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "cat on the mat");
    // Re-save with different text (upsert).
    auto updated = makeRec("rec-1", "dog on the rug");
    ASSERT_TRUE(storage->facade().createMemory(updated).ok());

    // Search for old text — should not find it.
    auto ctx1 = doRetrieve(*storage, "cat mat");
    EXPECT_TRUE(ctx1.items.empty())
        << "old text should not be found after update";

    // Search for new text — should find it.
    auto ctx2 = doRetrieve(*storage, "dog rug");
    ASSERT_EQ(ctx2.items.size(), 1u);
    EXPECT_EQ(ctx2.items[0].text, "dog on the rug");
}

// ---------------------------------------------------------------------------
// Status change is reflected in search.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, StatusChangeReflectedInSearch) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "cat on the mat");

    // Initially findable.
    auto ctx1 = doRetrieve(*storage, "cat");
    EXPECT_EQ(ctx1.items.size(), 1u);

    // Retract — should no longer be found.
    auto now = std::chrono::system_clock::now();
    ASSERT_TRUE(storage->facade().retractMemory(
        mem::MemoryId("rec-1"), now).ok());

    auto ctx2 = doRetrieve(*storage, "cat");
    EXPECT_TRUE(ctx2.items.empty())
        << "retracted record should not be found";
}

// ---------------------------------------------------------------------------
// Deletion removes from search results.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, DeletionRemovesFromSearch) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "cat on the mat");

    // Delete via raw SQL.
    auto& db = storage->database();
    auto err = db.exec("DELETE FROM memory_records WHERE id = 'rec-1';");
    ASSERT_TRUE(err.empty()) << err;

    auto ctx = doRetrieve(*storage, "cat");
    EXPECT_TRUE(ctx.items.empty())
        << "deleted record should not be found";
}

// ---------------------------------------------------------------------------
// Index and data persist after close and reopen.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, PersistsAfterReopen) {
    {
        auto storage = openStorage();
        ASSERT_NE(storage, nullptr);
        auto r = makeRec("persist-1", "persistent cat record");
        ASSERT_TRUE(storage->facade().createMemory(r).ok());
    }

    {
        auto storage = openStorage();
        ASSERT_NE(storage, nullptr);
        auto ctx = doRetrieve(*storage, "cat");
        ASSERT_EQ(ctx.items.size(), 1u);
        EXPECT_EQ(ctx.items[0].text, "persistent cat record");
    }
}

// ---------------------------------------------------------------------------
// Retrieval does not modify database state.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, RetrievalDoesNotModifyDatabase) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "cat on the mat");

    auto& db = storage->database();
    auto countRecords = [&db]() -> int {
        sqlite3_stmt* stmt = nullptr;
        sqlite3_prepare_v2(db.raw(),
            "SELECT COUNT(*) FROM memory_records;", -1, &stmt, nullptr);
        sqlite3_step(stmt);
        int count = sqlite3_column_int(stmt, 0);
        sqlite3_finalize(stmt);
        return count;
    };

    int before = countRecords();

    for (int i = 0; i < 3; ++i) {
        storage->retriever().retrieve("cat", 5, 4000);
    }

    EXPECT_EQ(countRecords(), before)
        << "database state must not change after retrieval";
}

// ---------------------------------------------------------------------------
// NullMemoryRetriever always returns empty.
// ---------------------------------------------------------------------------
TEST(MemoryRetrieverNullTest, NullRetrieverReturnsEmpty) {
    mem::NullMemoryRetriever nullRetriever;
    auto res = nullRetriever.retrieve("anything", 5, 4000);
    ASSERT_TRUE(res.ok()) << res.error().message;
    EXPECT_TRUE(res.value().items.empty());
}

// ===========================================================================
// Natural language Russian search
// ===========================================================================

// ---------------------------------------------------------------------------
// Natural Russian query finds a relevant record.
// Memory: "Пользователь предпочитает кофе латте без сахара"
// Query: "кофе латте" — два слова, которые точно есть в записи.
// FTS5 ищет по отдельным термам (implicit AND), так что оба слова
// должны присутствовать в документе.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, NaturalRussianQueryFindsRecord) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "pref-1",
                 "Пользователь предпочитает кофе латте без сахара");

    // "кофе латте" — два слова, которые точно есть в записи.
    // FTS5 ищет их как implicit AND (оба слова должны присутствовать).
    auto ctx = doRetrieve(*storage, "кофе латте");
    ASSERT_EQ(ctx.items.size(), 1u);
    EXPECT_EQ(ctx.items[0].text,
              "Пользователь предпочитает кофе латте без сахара");
}

// ---------------------------------------------------------------------------
// FTS query safety: special sequences don't break MATCH.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, FtsQuerySafety) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "The cat sits on the mat");

    // Each query must not throw and must not produce an error.
    // Some may return results, some may not — the point is no crash/error.
    const char* queries[] = {
        "cat \"quote\"",
        "cat (bracket)",
        "cat - dash",
        "cat AND mat",
        "cat OR dog",
        "cat NOT dog",
        "cat*",
        "\"cat mat\"",
        "cat (mat OR rug)",
        "col:value",
        "NEAR(cat, mat)",
        "cat\"mat",
        "\"\"cat\"\"",
        "cat; DROP TABLE memory_records;--",
        "cat' OR '1'='1",
        "cat\010ackslash",
        "cat\000null",
    };
    for (const char* query : queries) {
        auto& r = storage->retriever();
        auto res = r.retrieve(query, 5, 4000);
        EXPECT_TRUE(res.ok())
            << "query failed: " << res.error().message;
    }
}

// ===========================================================================
// Sensitivity filtering
// ===========================================================================

// ---------------------------------------------------------------------------
// Confidential records are never returned by the retriever.
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, ConfidentialRecordsExcluded) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);

    // Create an Ordinary record and a Confidential record with the same text.
    auto now = std::chrono::system_clock::now();
    auto ordinaryRec = mem::MemoryRecord::create(
        mem::MemoryId("ord-1"), mem::MemoryKind::Fact,
        mem::MemoryOrigin::UserStatement, "secret cat fact",
        0.85f, 0.5f, mem::Sensitivity::Ordinary, now, now,
        std::nullopt, "{}", 1);
    ASSERT_TRUE(ordinaryRec.ok());
    ASSERT_TRUE(storage->facade().createMemory(ordinaryRec.value()).ok());

    auto confidentialRec = mem::MemoryRecord::create(
        mem::MemoryId("conf-1"), mem::MemoryKind::Fact,
        mem::MemoryOrigin::UserStatement, "secret cat fact",
        0.85f, 0.5f, mem::Sensitivity::Confidential, now, now,
        std::nullopt, "{}", 1);
    ASSERT_TRUE(confidentialRec.ok());
    ASSERT_TRUE(storage->facade().createMemory(confidentialRec.value()).ok());

    // Search should find ONLY the Ordinary record, not the Confidential one.
    auto ctx = doRetrieve(*storage, "secret cat fact");
    ASSERT_EQ(ctx.items.size(), 1u);
    // The returned item should be the Ordinary record (we can't directly
    // check sensitivity from MemoryContextItem, but there's only 1 result
    // instead of 2, proving Confidential was filtered).
}

// ---------------------------------------------------------------------------
// Personal records ARE returned (only Confidential is excluded).
// ---------------------------------------------------------------------------
TEST_F(MemoryRetrieverTest, PersonalRecordsIncluded) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);

    auto now = std::chrono::system_clock::now();
    auto personalRec = mem::MemoryRecord::create(
        mem::MemoryId("pers-1"), mem::MemoryKind::Preference,
        mem::MemoryOrigin::UserStatement, "personal cat preference",
        0.85f, 0.5f, mem::Sensitivity::Personal, now, now,
        std::nullopt, "{}", 1);
    ASSERT_TRUE(personalRec.ok());
    ASSERT_TRUE(storage->facade().createMemory(personalRec.value()).ok());

    auto ctx = doRetrieve(*storage, "personal cat");
    ASSERT_EQ(ctx.items.size(), 1u);
    EXPECT_EQ(ctx.items[0].text, "personal cat preference");
}
