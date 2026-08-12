#pragma once

#include "core/memory/RAG/MemoryRecord.h"
#include "core/memory/RAG/MemoryTypes.h"

#include <optional>

namespace memory {

// Абстрактный интерфейс репозитория записей памяти.
class IMemoryRecordRepository {
public:
    virtual ~IMemoryRecordRepository() = default;

    virtual MemoryResult<void> save(const MemoryRecord& record) = 0;

    virtual MemoryResult<std::optional<MemoryRecord>>
    findById(const MemoryId& id) = 0;

    virtual MemoryResult<void> updateStatus(const MemoryId& id,
                                           MemoryStatus status,
                                           MemoryTimestamp updatedAt) = 0;
};

} // namespace memory
