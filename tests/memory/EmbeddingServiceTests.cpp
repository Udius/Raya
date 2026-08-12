#include "core/memory/RAG/EmbeddingService.h"
#include "core/memory/RAG/IMemoryEmbeddingRepository.h"
#include "core/memory/RAG/MemoryTypes.h"
#include "EmbeddingClient.h"

#include <cmath>
#include <optional>

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace mem = memory;

// ===========================================================================
// Mock EmbeddingClient
// ===========================================================================

class MockEmbeddingClient : public EmbeddingClient {
public:
    MockEmbeddingClient()
        : EmbeddingClient(Endpoint{"", "", ""}) {}

    std::vector<float> embed(const std::string& text) override {
        text_ = text;
        // Return a fixed vector of 3072 dimensions.
        const size_t dim = 3072;
        std::vector<float> vec(dim, 1.0f / std::sqrt(static_cast<float>(dim)));
        return vec;
    }

    std::string lastText() const { return text_; }

private:
    std::string text_;
};

// ===========================================================================
// Mock IMemoryEmbeddingRepository
// ===========================================================================

class MockEmbeddingRepo : public mem::IMemoryEmbeddingRepository {
public:
    std::vector<float> lastSavedEmbedding;
    std::string lastSavedMemoryId;
    bool saveError = false;
    bool findHasValue = false;
    std::optional<std::vector<float>> findValue;

    mem::MemoryResult<void> saveEmbedding(
        const mem::MemoryId& memoryId,
        const std::vector<float>& embedding) override {
        lastSavedMemoryId = memoryId.value();
        lastSavedEmbedding = embedding;
        if (saveError) {
            return mem::MemoryError{
                mem::MemoryErrorCode::RepositoryFailure, "save error"};
        }
        return mem::MemoryResult<void>{};
    }

    mem::MemoryResult<std::optional<std::vector<float>>>
    findEmbedding(const mem::MemoryId& memoryId) override {
        lastSavedMemoryId = memoryId.value();
        if (findHasValue) {
            return findValue;
        }
        return std::optional<std::vector<float>>{};
    }
};

// ===========================================================================
// generateEmbedding — success
// ===========================================================================

TEST(EmbeddingServiceGenerate, SucceedsAndReturnsVector) {
    MockEmbeddingClient client;
    MockEmbeddingRepo repo;
    mem::EmbeddingService svc(client, repo);

    auto res = svc.generateEmbedding("test text");
    ASSERT_TRUE(res.ok());
    auto& vec = res.value();
    EXPECT_EQ(vec.size(), 3072u);
    EXPECT_EQ(client.lastText(), "test text");
}

TEST(EmbeddingServiceGenerate, DimensionIs3072) {
    MockEmbeddingClient client;
    MockEmbeddingRepo repo;
    mem::EmbeddingService svc(client, repo);

    auto res = svc.generateEmbedding("any text");
    ASSERT_TRUE(res.ok());
    EXPECT_EQ(res.value().size(), 3072u);
}

// ===========================================================================
// generateEmbedding — client throws
// ===========================================================================

class ThrowingEmbeddingClient : public EmbeddingClient {
public:
    ThrowingEmbeddingClient()
        : EmbeddingClient(Endpoint{"", "", ""}) {}
    std::vector<float> embed(const std::string&) override {
        throw std::runtime_error("client error");
    }
};

TEST(EmbeddingServiceGenerate, ClientExceptionReturnsError) {
    ThrowingEmbeddingClient client;
    MockEmbeddingRepo repo;
    mem::EmbeddingService svc(client, repo);

    auto res = svc.generateEmbedding("text");
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::RepositoryFailure);
    EXPECT_NE(res.error().message.find("EmbeddingService::generateEmbedding"), std::string::npos);
}

// ===========================================================================
// generateAndStore — success
// ===========================================================================

TEST(EmbeddingServiceStore, SavesEmbedding) {
    MockEmbeddingClient client;
    MockEmbeddingRepo repo;
    mem::EmbeddingService svc(client, repo);

    auto res = svc.generateAndStore(
        mem::MemoryId{"mem-1"}, "test text");
    ASSERT_TRUE(res.ok());
    EXPECT_EQ(repo.lastSavedMemoryId, "mem-1");
    EXPECT_EQ(repo.lastSavedEmbedding.size(), 3072u);
}

// ===========================================================================
// generateAndStore — embedding generation fails
// ===========================================================================

TEST(EmbeddingServiceStore, GenerationFailurePropagates) {
    ThrowingEmbeddingClient client;
    MockEmbeddingRepo repo;
    mem::EmbeddingService svc(client, repo);

    auto res = svc.generateAndStore(
        mem::MemoryId{"mem-2"}, "text");
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::RepositoryFailure);
    // repo.saveEmbedding should NOT have been called.
    EXPECT_TRUE(repo.lastSavedMemoryId.empty());
}

// ===========================================================================
// generateAndStore — repo save fails
// ===========================================================================

TEST(EmbeddingServiceStore, RepoSaveFailurePropagates) {
    MockEmbeddingClient client;
    MockEmbeddingRepo repo;
    repo.saveError = true;
    mem::EmbeddingService svc(client, repo);

    auto res = svc.generateAndStore(
        mem::MemoryId{"mem-3"}, "text");
    ASSERT_FALSE(res.ok());
    EXPECT_EQ(res.error().code, mem::MemoryErrorCode::RepositoryFailure);
}

// ===========================================================================
// findEmbedding (via repo mock)
// ===========================================================================

TEST(EmbeddingServiceRepo, FindEmbeddingMiss) {
    MockEmbeddingClient client;
    MockEmbeddingRepo repo;
    repo.findHasValue = false;
    mem::EmbeddingService svc(client, repo);

    // findEmbedding is not a method of EmbeddingService, only of the repo.
    // This test verifies the mock repo behavior.
    auto res = repo.findEmbedding(mem::MemoryId{"miss"});
    ASSERT_TRUE(res.ok());
    EXPECT_FALSE(res.value().has_value());
}

TEST(EmbeddingServiceRepo, FindEmbeddingHit) {
    MockEmbeddingClient client;
    MockEmbeddingRepo repo;
    repo.findHasValue = true;
    repo.findValue = {1.0f, 2.0f, 3.0f};
    mem::EmbeddingService svc(client, repo);

    auto res = repo.findEmbedding(mem::MemoryId{"hit"});
    ASSERT_TRUE(res.ok());
    ASSERT_TRUE(res.value().has_value());
    EXPECT_EQ(res.value()->size(), 3u);
    EXPECT_FLOAT_EQ((*res.value())[0], 1.0f);
}
