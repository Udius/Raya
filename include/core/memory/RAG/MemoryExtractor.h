#pragma once

#include "core/memory/RAG/IMemoryRecordRepository.h"
#include "core/memory/RAG/MemoryFacade.h"
#include "core/memory/RAG/MemoryTypes.h"
#include "IOpenAIChat.h"
#include "common/ILogger.h"

#include <functional>
#include <string>
#include <memory>

namespace memory {

// A fact extracted from conversation.
struct ExtractedFact {
    std::string text;
    float confidence;
    float importance;
};

// Interface for extracting facts from conversation messages and storing them in Memory.
class IMemoryExtractor {
public:
    virtual ~IMemoryExtractor() = default;

    // Extract and store facts from a conversation turn.
    // @param userMessage   — the user's message text
    // @param agentResponse — the agent's response (optional, for context)
    // @param userId        — identifier of the user (owner of extracted records)
    // @return number of saved facts, or error
    virtual MemoryResult<std::vector<ExtractedFact>> extractAndStore(
        const std::string& userMessage,
        const std::string& agentResponse,
        const EntityId& userId) = 0;
};

// Фабрика для создания IMemoryExtractor.
// @param openAI          — LLM client для экстракции фактов
// @param facade          — MemoryFacade для сохранения записей
// @param logger          — логгер
// @param schemaVersion   — версия схемы БД
// @param transactionRunner — опциональный runner для атомарных операций
//                            (если nullptr, транзакции не используются)
std::shared_ptr<IMemoryExtractor> createMemoryExtractor(
    IOpenAIChat* openAI,
    MemoryFacade& facade,
    std::shared_ptr<common::ILogger> logger,
    uint32_t schemaVersion,
    std::function<MemoryResult<void>(std::function<MemoryResult<void>()>)> transactionRunner = nullptr);

} // namespace memory
