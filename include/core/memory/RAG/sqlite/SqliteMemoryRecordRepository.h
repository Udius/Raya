#pragma once

#include "core/memory/RAG/IMemoryRecordRepository.h"
#include "core/memory/RAG/sqlite/SqliteDatabase.h"

namespace memory::sqlite {

class SqliteMemoryRecordRepository : public memory::IMemoryRecordRepository {
public:
    explicit SqliteMemoryRecordRepository(Database& db);

    MemoryResult<void> save(const MemoryRecord& record) override;

    MemoryResult<std::optional<MemoryRecord>>
    findById(const MemoryId& id) override;

    MemoryResult<void> updateStatus(const MemoryId& id,
                                    MemoryStatus status,
                                    MemoryTimestamp updatedAt) override;

private:
    MemoryError bindRecord(sqlite3_stmt* stmt, const MemoryRecord& record);
    std::optional<MemoryRecord> readRecord(sqlite3_stmt* stmt);

    Database& db_;
};

} // namespace memory::sqlite
