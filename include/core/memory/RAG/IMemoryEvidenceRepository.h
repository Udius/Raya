#pragma once

#include "core/memory/RAG/MemoryEvidence.h"
#include "core/memory/RAG/MemoryTypes.h"

#include <vector>

namespace memory {

// Абстрактный интерфейс репозитория источников памяти.
class IMemoryEvidenceRepository {
public:
    virtual ~IMemoryEvidenceRepository() = default;

    virtual MemoryResult<void> save(const MemoryEvidence& evidence) = 0;

    virtual MemoryResult<std::vector<MemoryEvidence>>
    findByMemoryId(const MemoryId& memoryId) = 0;
};

} // namespace memory
