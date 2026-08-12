#pragma once

#include "EmbeddingClient.h"
#include "core/memory/RAG/IMemoryEmbeddingRepository.h"
#include "core/memory/RAG/MemoryTypes.h"

#include <string>
#include <vector>

namespace memory {

// Сервис-мост между EmbeddingClient и IMemoryEmbeddingRepository.
// Генерирует embedding для текста и сохраняет его в репозиторий.
class EmbeddingService {
public:
    EmbeddingService(EmbeddingClient& client,
                     IMemoryEmbeddingRepository& repo);

    /// Генерирует embedding для заданного текста.
    MemoryResult<std::vector<float>> generateEmbedding(
        const std::string& text);

    /// Генерирует embedding и сохраняет его для заданной записи памяти.
    MemoryResult<void> generateAndStore(
        const MemoryId& memoryId,
        const std::string& text);

private:
    EmbeddingClient& client_;
    IMemoryEmbeddingRepository& repo_;
};

} // namespace memory
