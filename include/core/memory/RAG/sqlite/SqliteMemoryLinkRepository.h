#pragma once

#include "core/memory/RAG/IMemoryLinkRepository.h"
#include "core/memory/RAG/sqlite/SqliteDatabase.h"

namespace memory::sqlite {

class SqliteMemoryLinkRepository : public memory::IMemoryLinkRepository {
public:
    explicit SqliteMemoryLinkRepository(Database& db);

    MemoryResult<void> save(const MemoryLink& link) override;

    MemoryResult<std::vector<MemoryLink>>
    findOutgoing(const MemoryId& from) override;

    MemoryResult<std::vector<MemoryLink>>
    findIncoming(const MemoryId& to) override;

private:
    Database& db_;
};

} // namespace memory::sqlite
