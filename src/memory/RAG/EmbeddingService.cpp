#include "core/memory/RAG/EmbeddingService.h"

#include <iostream>

namespace memory {

EmbeddingService::EmbeddingService(EmbeddingClient& client,
                                   IMemoryEmbeddingRepository& repo)
    : client_(client)
    , repo_(repo) {}

MemoryResult<std::vector<float>> EmbeddingService::generateEmbedding(
    const std::string& text) {
    
    try {
        auto embedding = client_.embed(text);
        return embedding;
    } catch (const std::exception& e) {
        return MemoryError{
            MemoryErrorCode::RepositoryFailure,
            std::string("EmbeddingService::generateEmbedding: ") + e.what()};
    }
}

MemoryResult<void> EmbeddingService::generateAndStore(
    const MemoryId& memoryId,
    const std::string& text) {
    
    // 1. Генерируем embedding.
    auto embeddingRes = generateEmbedding(text);
    if (!embeddingRes.ok()) {
        return embeddingRes.error();
    }

    // 2. Сохраняем в репозиторий.
    auto saveRes = repo_.saveEmbedding(memoryId, embeddingRes.value());
    if (!saveRes.ok()) {
        return saveRes.error();
    }

    return MemoryResult<void>{};
}

} // namespace memory
