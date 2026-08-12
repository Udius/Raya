#pragma once
#include "core/IMessageHandler.h"
#include "telegram/ITelegramClient.h"
#include "IOpenAIChat.h"
#include "common/ILogger.h"
#include "common/UserOutput.h"
#include "core/SelfModelManager.h"
#include "core/WorkingMemory.h"
#include "core/memory/RAG/IMemoryRetriever.h"
#include "core/memory/RAG/MemoryExtractor.h"

#include "core/ToolRegistry.h"

#include <memory>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <cstdint>
#include <chrono>
#include <optional>

namespace core {

class LLMMessageHandler : public IMessageHandler {
public:
    LLMMessageHandler(
        std::shared_ptr<IOpenAIChat> openAI,
        std::shared_ptr<common::ILogger> logger,
        const std::string& systemPrompt,
        int maxHistoryTokens,
        std::shared_ptr<ToolRegistry> toolRegistry,
        memory::IMemoryRetriever* memoryRetriever,
        std::shared_ptr<common::UserOutput> userOutput = nullptr,
        std::shared_ptr<SelfModelManager> selfModel = nullptr,
        int updateAfterNResponses = 5,
        bool rebuildIntentCache = false,
        std::shared_ptr<telegram::ITelegramClient> telegramClient = nullptr,
        memory::IMemoryExtractor* memoryExtractor = nullptr
    );

    std::string handle(const event::Event& event) override;

    /**
     * @brief Обработать массив сообщений от пользователя (асинхронно).
     * @return future с текстом ответа
     */
    std::future<std::string> handleBatchAsync(int64_t chatId, 
                                                const std::vector<BatchMessage>& batchMessages) override;

    // Доступ к WorkingMemory для подключения зависимостей
    std::shared_ptr<WorkingMemory> getWorkingMemory() const { return workingMemory_; }

    // Public for testing — builds the Memory Context message without side effects.
    // candidateTexts is filled with the retrieved memory texts for display.
    std::string buildMemoryContextMessage(const std::string& userText,
                                          std::vector<std::string>& candidateTexts);
    void injectMemoryContext(int64_t chatId,
                             std::vector<IOpenAIChat::Message>& history,
                             const std::string& userText);

private:
    // Вспомогательная структура для возврата из extractMessageData
    struct ExtractedMessage {
        int64_t chatId;
        std::string userText;
    };

    // Подсчёт токенов и обрезка истории
    int countTokens(const std::string& text) const;
    void trimHistoryByTokens(std::vector<IOpenAIChat::Message>& history) const;

    // Управление историей для конкретного chatId
    std::vector<IOpenAIChat::Message>& getHistory(int64_t chatId);
    void saveHistoryForUser(int64_t chatId, const std::vector<IOpenAIChat::Message>& history) const;
    void loadHistoryForUser(int64_t chatId);
    std::string historyFilePathForUser(int64_t chatId) const;
    void ensureWorkingMemoryLoaded(int64_t chatId);

    // Разбиение handle
    std::optional<ExtractedMessage> extractMessageData(const event::Event& event);
    std::string handleConsolidationCommand(int64_t chatId);
    void prepareUserMessage(int64_t chatId, const std::string& userText,
                            std::vector<IOpenAIChat::Message>& history);
    std::string buildSystemPrompt(int64_t chatId, const std::string& userText);
    void executeToolCalls(int64_t chatId,
                          const std::vector<IOpenAIChat::ToolCall>& toolCalls,
                          std::vector<IOpenAIChat::Message>& history);
    std::string processFinalAnswer(int64_t chatId,
                                   const std::string& userText,
                                   const std::string& answer,
                                   std::vector<IOpenAIChat::Message>& fullHistory);
    std::string handleMaxIterationsExceeded(int64_t chatId, const std::string& userText);

    // Определение стиля последнего высказывания пользователя — делегируется WorkingMemory
    // (оставляю на случай использования вне контекста рабочей памяти)

    // Поля
    int updateAfterNResponses_;
    int responseCount_ = 0;
    std::shared_ptr<SelfModelManager> selfModel_;
    std::shared_ptr<IOpenAIChat> openAI_;
    std::shared_ptr<common::ILogger> logger_;
    std::shared_ptr<common::UserOutput> userOutput_;
    std::string systemPrompt_;
    std::unordered_map<int64_t, std::vector<IOpenAIChat::Message>> userHistories_;
    mutable std::mutex historiesMutex_;
    int maxHistoryTokens_;
    std::string historyDir_;
    std::shared_ptr<ToolRegistry> toolRegistry_;
    std::unordered_set<int64_t> loadedChats_;

    // Рабочая память (вынесена в отдельный класс)
    std::shared_ptr<WorkingMemory> workingMemory_;

    // Telegram-клиент (через интерфейс)
    std::shared_ptr<telegram::ITelegramClient> client_;

    // Read-only memory retriever — non-owning pointer (nullptr if disabled).
    memory::IMemoryRetriever* memoryRetriever_ = nullptr;

    // Fact extractor for long-term memory — non-owning pointer (nullptr if disabled).
    memory::IMemoryExtractor* memoryExtractor_ = nullptr;
    int maxContextChars_ = 8000;
    int64_t currentChatId_ = 0;

    static constexpr int MAX_TOOL_ITERATIONS = 5;
};

} // namespace core
