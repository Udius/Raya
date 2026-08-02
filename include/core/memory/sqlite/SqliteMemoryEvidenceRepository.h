#pragma once

#include "core/memory/IMemoryEvidenceRepository.h"
#include "core/memory/sqlite/SqliteDatabase.h"

namespace memory::sqlite {

class SqliteMemoryEvidenceRepository : public memory::IMemoryEvidenceRepository {
public:
    explicit SqliteMemoryEvidenceRepository(Database& db);

    MemoryResult<void> save(const MemoryEvidence& evidence) override;

    MemoryResult<std::vector<MemoryEvidence>>
    findByMemoryId(const MemoryId& memoryId) override;

private:
    Database& db_;
};

} // namespace memory::sqlite
