#pragma once

#include "core/memory/RAG/MemoryTypes.h"

#include <optional>
#include <vector>

namespace memory {

// Интерфейс репозитория embedding-векторов памяти.
class IMemoryEmbeddingRepository {
public:
    virtual ~IMemoryEmbeddingRepository() = default;

    /// Сохраняет embedding-вектор для заданной записи памяти.
    virtual MemoryResult<void> saveEmbedding(
        const MemoryId& memoryId,
        const std::vector<float>& embedding) = 0;

    /// Возвращает embedding-вектор для записи памяти, если он существует.
    virtual MemoryResult<std::optional<std::vector<float>>>
        findEmbedding(const MemoryId& memoryId) = 0;
};

} // namespace memory
