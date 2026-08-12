#pragma once

#include "core/memory/RAG/EmbeddingService.h"
#include "core/memory/RAG/IMemoryEntityLinkRepository.h"
#include "core/memory/RAG/IMemoryEvidenceRepository.h"
#include "core/memory/RAG/IMemoryLinkRepository.h"
#include "core/memory/RAG/IMemoryRecordRepository.h"
#include "core/memory/RAG/MemoryEvidence.h"
#include "core/memory/RAG/MemoryLinks.h"
#include "core/memory/RAG/MemoryRecord.h"
#include "core/memory/RAG/MemoryTypes.h"

#include <optional>

namespace memory {

// Главная публичная точка входа в модуль памяти.
// Не хранит данные самостоятельно — только координирует репозитории
// и применяет доменные правила.
class MemoryFacade {
public:
    MemoryFacade(IMemoryRecordRepository& recordRepository,
                 IMemoryEvidenceRepository& evidenceRepository,
                 IMemoryEntityLinkRepository& entityLinkRepository,
                 IMemoryLinkRepository& linkRepository,
                 TransactionRunner transactionRunner,
                 EmbeddingService* embeddingService = nullptr);

    MemoryResult<void> createMemory(MemoryRecord record);

    MemoryResult<std::optional<MemoryRecord>> getMemory(const MemoryId& id);

    MemoryResult<void> addEvidence(const MemoryEvidence& evidence);

    MemoryResult<void> linkEntity(const MemoryEntityLink& link);

    MemoryResult<void> linkMemories(const MemoryLink& link);

    MemoryResult<void> retractMemory(const MemoryId& id, MemoryTimestamp updatedAt);

    MemoryResult<void> archiveMemory(const MemoryId& id, MemoryTimestamp updatedAt);

    MemoryResult<void> supersedeMemory(const MemoryRecord& replacement,
                                      const MemoryId& replacedId,
                                      const MemoryTimestamp updatedAt);

private:
    IMemoryRecordRepository& recordRepository_;
    IMemoryEvidenceRepository& evidenceRepository_;
    IMemoryEntityLinkRepository& entityLinkRepository_;
    IMemoryLinkRepository& linkRepository_;
    TransactionRunner transactionRunner_;
    EmbeddingService* embeddingService_;
};

} // namespace memory
