#pragma once

#include "core/memory/RAG/MemoryTypes.h"

#include <optional>
#include <string>

namespace memory {

// Источник, на основании которого появилась запись памяти.
struct MemoryEvidence {
    EvidenceId id;               // Уникальный идентификатор доказательства (UUID v4)
    MemoryId memoryId;           // ID записи памяти, к которой относится доказательство
    EvidenceType type;           // Тип доказательства (Message, ToolCall, ExternalAPI, SystemEvent)
    ExternalRef sourceRef;       // Ссылка на источник (chat:123, tool:456, api:789)
                                 // Следует разбить на: messageId, userId, chatId ?

    std::optional<std::string> excerpt; // Цитата/текст из источника (опционально)
    MemoryTimestamp createdAt;   // Временная метка создания доказательства (ms since epoch)
};

} // namespace memory
