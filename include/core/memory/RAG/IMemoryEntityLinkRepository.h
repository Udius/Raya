#pragma once

#include "core/memory/RAG/MemoryLinks.h"
#include "core/memory/RAG/MemoryTypes.h"

#include <vector>

namespace memory {

// Абстрактный интерфейс репозитория связей памяти с сущностями.
class IMemoryEntityLinkRepository {
public:
    virtual ~IMemoryEntityLinkRepository() = default;

    virtual MemoryResult<void> save(const MemoryEntityLink& link) = 0;

    virtual MemoryResult<std::vector<MemoryEntityLink>>
    findByMemoryId(const MemoryId& memoryId) = 0;

    virtual MemoryResult<std::vector<MemoryEntityLink>>
    findByEntityId(const EntityId& entityId) = 0;
};

} // namespace memory
