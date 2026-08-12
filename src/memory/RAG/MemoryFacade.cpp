#include "core/memory/RAG/MemoryFacade.h"

namespace memory {

MemoryFacade::MemoryFacade(IMemoryRecordRepository& recordRepository,
                           IMemoryEvidenceRepository& evidenceRepository,
                           IMemoryEntityLinkRepository& entityLinkRepository,
                           IMemoryLinkRepository& linkRepository,
                           TransactionRunner transactionRunner,
                           EmbeddingService* embeddingService)
    : recordRepository_(recordRepository)
    , evidenceRepository_(evidenceRepository)
    , entityLinkRepository_(entityLinkRepository)
    , linkRepository_(linkRepository)
    , transactionRunner_(std::move(transactionRunner))
    , embeddingService_(embeddingService) {}

MemoryResult<void> MemoryFacade::createMemory(MemoryRecord record) {
    // 1. Сохраняем запись памяти.
    auto saveRes = recordRepository_.save(record);
    if (!saveRes.ok()) {
        return saveRes;
    }

    // 2. Если EmbeddingService подключён, генерируем и сохраняем embedding.
    //    Ошибка генерации embedding не блокирует сохранение записи —
    //    запись остаётся доступной для лексического поиска.
    if (embeddingService_) {
        auto embedRes = embeddingService_->generateAndStore(
            record.id(), record.text());
        if (!embedRes.ok()) {
            // Warning-level лог: запись сохранена, но без embedding.
            // Вызыватель (например, LLMMessageHandler) должен залогировать
            // эту ошибку на уровне warn, а не error.
            (void)embedRes.error(); // ignored — embedding is optional
        }
    }

    return MemoryResult<void>{};
}

MemoryResult<std::optional<MemoryRecord>>
MemoryFacade::getMemory(const MemoryId& id) {
    return recordRepository_.findById(id);
}

MemoryResult<void> MemoryFacade::addEvidence(const MemoryEvidence& evidence) {
    return evidenceRepository_.save(evidence);
}

MemoryResult<void> MemoryFacade::linkEntity(const MemoryEntityLink& link) {
    return entityLinkRepository_.save(link);
}

MemoryResult<void> MemoryFacade::linkMemories(const MemoryLink& link) {
    return linkRepository_.save(link);
}

MemoryResult<void> MemoryFacade::retractMemory(const MemoryId& id,
                                               MemoryTimestamp updatedAt) {
    auto found = recordRepository_.findById(id);
    if (!found.ok()) {
        return found.error();
    }
    if (!found.value().has_value()) {
        return MemoryError{MemoryErrorCode::NotFound,
                           "retractMemory: memory not found"};
    }

    MemoryRecord record = *found.value();
    auto transitionRes = record.retract(updatedAt);
    if (!transitionRes.ok()) {
        return transitionRes;
    }

    return recordRepository_.updateStatus(id, MemoryStatus::Retracted, updatedAt);
}

MemoryResult<void> MemoryFacade::archiveMemory(const MemoryId& id,
                                               MemoryTimestamp updatedAt) {
    auto found = recordRepository_.findById(id);
    if (!found.ok()) {
        return found.error();
    }
    if (!found.value().has_value()) {
        return MemoryError{MemoryErrorCode::NotFound,
                           "archiveMemory: memory not found"};
    }

    MemoryRecord record = *found.value();
    auto transitionRes = record.archive(updatedAt);
    if (!transitionRes.ok()) {
        return transitionRes;
    }

    return recordRepository_.updateStatus(id, MemoryStatus::Archived, updatedAt);
}

MemoryResult<void> MemoryFacade::supersedeMemory(const MemoryRecord& replacement,
                                                 const MemoryId& replacedId,
                                                 const MemoryTimestamp updatedAt) {
    // 1. Получить старую запись (чтение — вне транзакции).
    auto found = recordRepository_.findById(replacedId);
    if (!found.ok()) {
        return found.error();
    }
    if (!found.value().has_value()) {
        return MemoryError{MemoryErrorCode::NotFound,
                           "supersedeMemory: replaced memory not found"};
    }

    const MemoryRecord& oldRecord = *found.value();

    // 2. Старая запись должна быть Active.
    if (oldRecord.status() != MemoryStatus::Active) {
        return MemoryError{MemoryErrorCode::Conflict,
                           "supersedeMemory: replaced memory must be Active"};
    }

    // 3. replacement должен иметь другой MemoryId.
    if (replacement.id() == replacedId) {
        return MemoryError{MemoryErrorCode::InvalidArgument,
                           "supersedeMemory: replacement must have a different id"};
    }

    // 4. Проверить доменный переход на локальной копии до любых операций записи.
    MemoryRecord oldRecordCopy = *found.value();
    auto transitionRes = oldRecordCopy.markSuperseded(updatedAt);
    if (!transitionRes.ok()) {
        return transitionRes;
    }

    // 5. Выполнить все записи атомарно внутри одной транзакции.
    if (!transactionRunner_) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "supersedeMemory: TransactionRunner is required"};
    }

    auto doWrites = [&]() -> MemoryResult<void> {
        // Сохранить replacement.
        auto saveRes = recordRepository_.save(replacement);
        if (!saveRes.ok()) {
            return saveRes;
        }

        // Создать и сохранить связь Supersedes.
        auto linkRes = MemoryLink::create(replacement.id(), replacedId,
                                          MemoryLinkType::Supersedes);
        if (!linkRes.ok()) {
            return linkRes.error();
        }
        auto linkSaveRes = linkRepository_.save(linkRes.value());
        if (!linkSaveRes.ok()) {
            return linkSaveRes;
        }

        // Перевести старую запись в Superseded.
        auto statusRes = recordRepository_.updateStatus(replacedId,
                                                        MemoryStatus::Superseded,
                                                        updatedAt);
        if (!statusRes.ok()) {
            return statusRes;
        }

        return MemoryResult<void>{};
    };

    return transactionRunner_(doWrites);
}

} // namespace memory
