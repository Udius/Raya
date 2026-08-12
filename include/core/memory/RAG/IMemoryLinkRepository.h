#pragma once

#include "core/memory/RAG/MemoryLinks.h"
#include "core/memory/RAG/MemoryTypes.h"

#include <vector>

namespace memory {

// Абстрактный интерфейс репозитория связей между записями памяти.
class IMemoryLinkRepository {
public:
    virtual ~IMemoryLinkRepository() = default;

    virtual MemoryResult<void> save(const MemoryLink& link) = 0;

    virtual MemoryResult<std::vector<MemoryLink>>
    findOutgoing(const MemoryId& from) = 0;

    virtual MemoryResult<std::vector<MemoryLink>>
    findIncoming(const MemoryId& to) = 0;
};

} // namespace memory
