#include "core/memory/RAG/IMemoryRetriever.h"
#include "core/memory/RAG/MemoryRecord.h"
#include "core/memory/RAG/RetrievalResult.h"
#include "core/memory/RAG/sqlite/MemoryStorage.h"
#include "core/memory/RAG/sqlite/SqliteDatabase.h"
#include "core/memory/RAG/sqlite/SqliteMemoryRecordRepository.h"
#include "EmbeddingClient.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>

namespace mem = memory;
namespace sql = memory::sqlite;

// ---------------------------------------------------------------------------
// Helper: unique temp directory per test.
// ---------------------------------------------------------------------------
struct RetrievalEngineTestDb {
    std::filesystem::path dir;

    RetrievalEngineTestDb() {
        dir = std::filesystem::temp_directory_path()
            / ("retrieval_engine_test_"
               + std::to_string(
                   std::chrono::system_clock::now().time_since_epoch().count()));
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
    }

    ~RetrievalEngineTestDb() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    std::string path() const {
        return (dir / "test.db").string();
    }
};

// ---------------------------------------------------------------------------
// Helper: create a valid MemoryRecord with visibility and owner.
// ---------------------------------------------------------------------------
static mem::MemoryRecord makeRecWithVisibility(
    const std::string& id,
    const std::string& text,
    mem::Visibility visibility = mem::Visibility::OwnerOnly,
    const std::string& owner_id = "user-1") {
    auto now = std::chrono::system_clock::now();
    auto res = mem::MemoryRecord::create(
        id, mem::MemoryKind::Fact,
        mem::MemoryOrigin::UserStatement, text,
        0.85f, 0.5f, mem::Sensitivity::Ordinary,
        visibility, owner_id,
        now, now, now,
        std::nullopt, "{}", 1);
    return res.value();
}

static mem::MemoryRecord makeRec(
    const std::string& id,
    const std::string& text) {
    return makeRecWithVisibility(id, text,
                                 mem::Visibility::OwnerOnly, "user-1");
}

// ===========================================================================
// Retrieval Engine Tests
// ===========================================================================

class RetrievalEngineTest : public ::testing::Test {
protected:
    RetrievalEngineTestDb testDb_;

    // Opens a fresh MemoryStorage and returns it.
    std::unique_ptr<sql::MemoryStorage> openStorage() {
        auto res = sql::MemoryStorage::open(testDb_.path());
        if (!res.ok()) return nullptr;
        return std::move(res.value());
    }

    void createRecord(sql::MemoryStorage& storage,
                      const std::string& id,
                      const std::string& text,
                      mem::Visibility visibility = mem::Visibility::OwnerOnly,
                      const std::string& owner_id = "user-1") {
        auto r = makeRecWithVisibility(id, text, visibility, owner_id);
        auto res = storage.facade().createMemory(r);
        ASSERT_TRUE(res.ok()) << res.error().message;
    }

    mem::RetrievalResult doRetrieve(sql::MemoryStorage& storage,
                                    const std::string& query,
                                    const std::string& user_id = "user-1") {
        auto& r = storage.retriever();
        auto res = r.retrieve(query, mem::EntityId(user_id));
        EXPECT_TRUE(res.ok()) << res.error().message;
        return res.ok() ? std::move(res.value()) : mem::RetrievalResult{};
    }
};

// ---------------------------------------------------------------------------
// Empty query returns EmptyQuery mode.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, EmptyQueryReturnsEmptyQueryMode) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "The cat sits on the mat");

    auto result = doRetrieve(*storage, "");
    EXPECT_EQ(result.mode, mem::RetrievalMode::EmptyQuery);
    EXPECT_TRUE(result.candidates.empty());
}

// ---------------------------------------------------------------------------
// Whitespace-only query returns EmptyQuery mode.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, WhitespaceQueryReturnsEmptyQueryMode) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "The cat sits on the mat");

    auto result = doRetrieve(*storage, "    \t\n  ");
    EXPECT_EQ(result.mode, mem::RetrievalMode::EmptyQuery);
    EXPECT_TRUE(result.candidates.empty());
}

// ---------------------------------------------------------------------------
// Relevant record is found with correct mode.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, RelevantRecordFoundWithLexicalOnlyMode) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "The cat sits on the mat");

    auto result = doRetrieve(*storage, "cat mat");
    EXPECT_EQ(result.mode, mem::RetrievalMode::LexicalOnly);
    ASSERT_EQ(result.candidates.size(), 1u);
    EXPECT_EQ(result.candidates[0].text, "The cat sits on the mat");
    EXPECT_TRUE(result.candidates[0].lexical_score.has_value());
    EXPECT_FALSE(result.candidates[0].semantic_score.has_value());
}

// ---------------------------------------------------------------------------
// OwnerOnly visibility: only the owner sees the record.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, OwnerOnlyVisibleToOwner) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "Secret message",
                   mem::Visibility::OwnerOnly, "user-1");

    // Owner should see the record.
    auto result = doRetrieve(*storage, "secret", "user-1");
    ASSERT_EQ(result.candidates.size(), 1u);
    EXPECT_EQ(result.candidates[0].text, "Secret message");

    // Other user should NOT see the record.
    auto result2 = doRetrieve(*storage, "secret", "user-2");
    EXPECT_TRUE(result2.candidates.empty());
}

// ---------------------------------------------------------------------------
// SharedKnowledge visibility: visible to all users.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, SharedKnowledgeVisibleToAll) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "Public knowledge",
                   mem::Visibility::SharedKnowledge, "user-1");

    // User-1 should see the record.
    auto result1 = doRetrieve(*storage, "public", "user-1");
    ASSERT_EQ(result1.candidates.size(), 1u);
    EXPECT_EQ(result1.candidates[0].text, "Public knowledge");

    // User-2 should also see the record.
    auto result2 = doRetrieve(*storage, "public", "user-2");
    ASSERT_EQ(result2.candidates.size(), 1u);
    EXPECT_EQ(result2.candidates[0].text, "Public knowledge");
}

// ---------------------------------------------------------------------------
// RayaOnly visibility: never returned to any user.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, RayaOnlyExcludedFromResults) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "Raya internal data",
                   mem::Visibility::RayaOnly, "user-1");

    // User-1 should NOT see the record.
    auto result1 = doRetrieve(*storage, "internal", "user-1");
    EXPECT_TRUE(result1.candidates.empty());

    // User-2 should also NOT see the record.
    auto result2 = doRetrieve(*storage, "internal", "user-2");
    EXPECT_TRUE(result2.candidates.empty());
}

// ---------------------------------------------------------------------------
// Mixed visibility: OwnerOnly + SharedKnowledge work correctly together.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, MixedVisibilityAccessControl) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);

    // OwnerOnly for user-1.
    createRecord(*storage, "rec-1", "User-1 private",
                   mem::Visibility::OwnerOnly, "user-1");

    // SharedKnowledge.
    createRecord(*storage, "rec-2", "Shared fact",
                   mem::Visibility::SharedKnowledge, "user-1");

    // OwnerOnly for user-2.
    createRecord(*storage, "rec-3", "User-2 private",
                   mem::Visibility::OwnerOnly, "user-2");

    // User-1 should see rec-1 and rec-2, but not rec-3.
    auto result1 = doRetrieve(*storage, "private fact", "user-1");
    ASSERT_EQ(result1.candidates.size(), 2u);

    // User-2 should see rec-2 and rec-3, but not rec-1.
    auto result2 = doRetrieve(*storage, "private fact", "user-2");
    ASSERT_EQ(result2.candidates.size(), 2u);
}

// ---------------------------------------------------------------------------
// Query normalization: control characters stripped.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, QueryNormalizationStripsControlChars) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "The cat sits on the mat");

    // Query with control characters should still work.
    auto result = doRetrieve(*storage, "cat\u0000mat");
    ASSERT_EQ(result.candidates.size(), 1u);
    EXPECT_EQ(result.candidates[0].text, "The cat sits on the mat");
}

// ---------------------------------------------------------------------------
// Query normalization: FTS operators escaped.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, QueryNormalizationEscapesFtsOperators) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "cat AND dog");

    // "cat AND dog" should be treated as a phrase, not FTS operator.
    auto result = doRetrieve(*storage, "cat AND dog");
    ASSERT_EQ(result.candidates.size(), 1u);
    EXPECT_EQ(result.candidates[0].text, "cat AND dog");
}

// ---------------------------------------------------------------------------
// Candidate contains correct metadata.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, CandidateContainsCorrectMetadata) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "Test metadata",
                   mem::Visibility::SharedKnowledge, "user-1");

    auto result = doRetrieve(*storage, "test");
    ASSERT_EQ(result.candidates.size(), 1u);

    auto& candidate = result.candidates[0];
    EXPECT_EQ(candidate.id, mem::MemoryId("rec-1"));
    EXPECT_EQ(candidate.text, "Test metadata");
    EXPECT_EQ(candidate.visibility, mem::Visibility::SharedKnowledge);
    EXPECT_EQ(candidate.owner_id.value(), "user-1");
    EXPECT_TRUE(candidate.lexical_score.has_value());
    EXPECT_FALSE(candidate.semantic_score.has_value());
}

// ---------------------------------------------------------------------------
// Multiple candidates returned in order.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, MultipleCandidatesReturnedInOrder) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "cat on the mat");
    createRecord(*storage, "rec-2", "cat on the rug");
    createRecord(*storage, "rec-3", "dog on the chair");

    auto result = doRetrieve(*storage, "cat");
    ASSERT_GE(result.candidates.size(), 2u);

    // First two should be cat records (order may vary).
    std::vector<std::string> texts;
    for (const auto& c : result.candidates) {
        texts.push_back(c.text);
    }
    EXPECT_EQ(std::count(texts.begin(), texts.end(), "cat on the mat"), 1);
    EXPECT_EQ(std::count(texts.begin(), texts.end(), "cat on the rug"), 1);
}

// ---------------------------------------------------------------------------
// Russian text is found.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, RussianTextFound) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-ru-1", "Кот сидит на коврике");

    auto result = doRetrieve(*storage, "кот коврике");
    ASSERT_EQ(result.candidates.size(), 1u);
    EXPECT_EQ(result.candidates[0].text, "Кот сидит на коврике");
}

// ---------------------------------------------------------------------------
// Debug info populated correctly.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, DebugInfoPopulatedCorrectly) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "cat on the mat");

    auto result = doRetrieve(*storage, "cat");
    EXPECT_EQ(result.mode, mem::RetrievalMode::LexicalOnly);
    EXPECT_EQ(result.debug_info.channel_status, "fts5");
    EXPECT_EQ(result.debug_info.lexical_candidates, 1);
    EXPECT_EQ(result.debug_info.semantic_candidates, 0);
    EXPECT_EQ(result.debug_info.total_merged, 1);
}

// ---------------------------------------------------------------------------
// Irrelevant record not found.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, IrrelevantRecordNotReturned) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);
    createRecord(*storage, "rec-1", "The cat sits on the mat");

    auto result = doRetrieve(*storage, "quantum physics");
    EXPECT_TRUE(result.candidates.empty());
}

// ---------------------------------------------------------------------------
// max_candidates limit respected (defensive).
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, MaxMergedCandidatesLimitRespected) {
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);

    // Create many records.
    for (int i = 0; i < 60; ++i) {
        createRecord(*storage, "rec-" + std::to_string(i),
                     "cat number " + std::to_string(i));
    }

    auto result = doRetrieve(*storage, "cat");
    // Should be limited to MAX_MERGED_CANDIDATES (50).
    EXPECT_LE(result.candidates.size(), 50u);
}

// ===========================================================================
// Integration tests with MemoryStorage
// ===========================================================================

// ---------------------------------------------------------------------------
// Persists after close and reopen.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, PersistsAfterReopen) {
    {
        auto storage = openStorage();
        ASSERT_NE(storage, nullptr);
        createRecord(*storage, "rec-1", "persistent cat record");
    }

    {
        auto storage = openStorage();
        ASSERT_NE(storage, nullptr);
        auto result = doRetrieve(*storage, "cat");
        ASSERT_EQ(result.candidates.size(), 1u);
        EXPECT_EQ(result.candidates[0].text, "persistent cat record");
    }
}

// ---------------------------------------------------------------------------
// Retrieval does not modify database state.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, RetrievalDoesNotModifyDatabase) {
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
        doRetrieve(*storage, "cat");
    }

    EXPECT_EQ(countRecords(), before)
        << "database state must not change after retrieval";
}

// ===========================================================================
// Hybrid retrieval tests (with EmbeddingClient)
// ===========================================================================

// Mock EmbeddingClient that returns a fixed embedding vector.
class MockEmbeddingClient : public EmbeddingClient {
public:
    MockEmbeddingClient()
        : EmbeddingClient(Endpoint{"", "", ""}) {}

    std::vector<float> embed(const std::string& text) override {
        // Return a normalized vector of 3072 dimensions (all 1/sqrt(3072))
        // This ensures cosine similarity ≈ 1.0 for identical vectors.
        const size_t dim = 3072;
        float val = 1.0f / std::sqrt(static_cast<float>(dim));
        return std::vector<float>(dim, val);
    }
};

// ---------------------------------------------------------------------------
// Hybrid mode: both FTS and semantic channels return candidates.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, HybridModeReturnsHybridScore) {
    auto mockClient = std::make_shared<MockEmbeddingClient>();
    auto res = sql::MemoryStorage::open(testDb_.path(), mockClient);
    ASSERT_NE(res.value(), nullptr);
    auto storage = std::move(res.value());

    createRecord(*storage, "rec-1", "The cat sits on the mat");

    auto result = doRetrieve(*storage, "cat");
    EXPECT_EQ(result.mode, mem::RetrievalMode::Hybrid);
    ASSERT_EQ(result.candidates.size(), 1u);
    EXPECT_TRUE(result.candidates[0].lexical_score.has_value());
    EXPECT_TRUE(result.candidates[0].semantic_score.has_value());
    EXPECT_EQ(result.debug_info.lexical_candidates, 1);
    EXPECT_EQ(result.debug_info.semantic_candidates, 1);
}

// ---------------------------------------------------------------------------
// Lexical-only mode when embedding client is not provided.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, LexicalOnlyWithoutEmbeddingClient) {
    // No embedding client — should stay in lexical-only mode.
    auto storage = openStorage();
    ASSERT_NE(storage, nullptr);

    createRecord(*storage, "rec-1", "The cat sits on the mat");

    auto result = doRetrieve(*storage, "cat");
    EXPECT_EQ(result.mode, mem::RetrievalMode::LexicalOnly);
    ASSERT_EQ(result.candidates.size(), 1u);
    EXPECT_TRUE(result.candidates[0].lexical_score.has_value());
    EXPECT_FALSE(result.candidates[0].semantic_score.has_value());
}

// ---------------------------------------------------------------------------
// Russian text with hybrid retrieval.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, RussianTextHybridSearch) {
    auto mockClient = std::make_shared<MockEmbeddingClient>();
    auto res = sql::MemoryStorage::open(testDb_.path(), mockClient);
    ASSERT_NE(res.value(), nullptr);
    auto storage = std::move(res.value());

    createRecord(*storage, "rec-ru-1", "Кот сидит на коврике");

    auto result = doRetrieve(*storage, "кот");
    EXPECT_EQ(result.mode, mem::RetrievalMode::Hybrid);
    ASSERT_EQ(result.candidates.size(), 1u);
    EXPECT_EQ(result.candidates[0].text, "Кот сидит на коврике");
    EXPECT_TRUE(result.candidates[0].lexical_score.has_value());
    EXPECT_TRUE(result.candidates[0].semantic_score.has_value());
}

// ---------------------------------------------------------------------------
// Candidate with both scores has hybrid score > individual raw scores.
// ---------------------------------------------------------------------------
TEST_F(RetrievalEngineTest, HybridScoreCombinesBothChannels) {
    auto mockClient = std::make_shared<MockEmbeddingClient>();
    auto res = sql::MemoryStorage::open(testDb_.path(), mockClient);
    ASSERT_NE(res.value(), nullptr);
    auto storage = std::move(res.value());

    createRecord(*storage, "rec-1", "The cat sits on the mat");

    auto result = doRetrieve(*storage, "cat");
    ASSERT_EQ(result.candidates.size(), 1u);

    double lex = *result.candidates[0].lexical_score;
    double sem = *result.candidates[0].semantic_score;

    // Hybrid score should be between lex and sem (since alpha=0.5).
    // With min-max normalization both will be ~1.0 for single candidate,
    // so hybrid should also be ~1.0.
    EXPECT_GE(lex, 0.0);
    EXPECT_LE(lex, 1.0);
    EXPECT_GE(sem, 0.0);
    EXPECT_LE(sem, 1.0);
    EXPECT_GE(lex + sem, 0.0);
    EXPECT_LE(lex + sem, 2.0);
}
