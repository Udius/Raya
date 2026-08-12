#pragma once

#include "core/memory/RAG/IMemoryEntityLinkRepository.h"
#include "core/memory/RAG/sqlite/SqliteDatabase.h"

namespace memory::sqlite {

class SqliteMemoryEntityLinkRepository
    : public memory::IMemoryEntityLinkRepository {
public:
    explicit SqliteMemoryEntityLinkRepository(Database& db);

    MemoryResult<void> save(const MemoryEntityLink& link) override;

    MemoryResult<std::vector<MemoryEntityLink>>
    findByMemoryId(const MemoryId& memoryId) override;

    MemoryResult<std::vector<MemoryEntityLink>>
    findByEntityId(const EntityId& entityId) override;

private:
    Database& db_;
};

} // namespace memory::sqlite
