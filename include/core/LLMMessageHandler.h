#pragma once
#include "core/IMessageHandler.h"
#include "IOpenAIChat.h"
#include "common/ILogger.h"
#include "common/UserOutput.h"
#include "core/SelfModelManager.h"
#include "core/WorkingMemory.h"
#include "core/RAGMemory.h"

#include <memory>
#include <functional>
#include <map>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <cstdint>
#include <chrono>

namespace core {

class ToolRegistry {
public:
    using ToolHandler = std::function<std::string(const nlohmann::json&)>;
    void registerTool(const std::string& name, ToolHandler handler);
    std::string execute(const std::string& name, const nlohmann::json& args) const;
    bool hasTool(const std::string& name) const;
private:
    std::map<std::string, ToolHandler> handlers_;
};

class LLMMessageHandler : public IMessageHandler {
public:
    LLMMessageHandler(
        std::shared_ptr<IOpenAIChat> openAI,
        std::shared_ptr<common::ILogger> logger,
        const std::string& systemPrompt,
        int maxHistoryTokens,
        std::shared_ptr<ToolRegistry> toolRegistry,
        const std::vector<IOpenAIChat::Tool>& availableTools = {},
        std::shared_ptr<common::UserOutput> userOutput = nullptr,
        std::shared_ptr<SelfModelManager> selfModel = nullptr,
        int updateAfterNResponses = 5,
        bool rebuildIntentCache = false,
        std::shared_ptr<core::RAGMemory> ragMemory = nullptr
    );
    std::string handle(const event::Event& event) override;

    // Доступ к WorkingMemory для подключения зависимостей
    std::shared_ptr<WorkingMemory> getWorkingMemory() const { return workingMemory_; }

private:
    // Подсчёт токенов и обрезка истории
    int countTokens(const std::string& text) const;
    void trimHistoryByTokens(std::vector<IOpenAIChat::Message>& history) const;

    // Управление историей для конкретного chatId
    std::vector<IOpenAIChat::Message>& getHistory(int64_t chatId);
    void saveHistoryForUser(int64_t chatId, const std::vector<IOpenAIChat::Message>& history) const;
    void loadHistoryForUser(int64_t chatId);
    std::string historyFilePathForUser(int64_t chatId) const;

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
    std::vector<IOpenAIChat::Tool> availableTools_;

    // Рабочая память (вынесена в отдельный класс)
    std::shared_ptr<WorkingMemory> workingMemory_;

    // Долговременная RAG-память
    std::shared_ptr<core::RAGMemory> ragMemory_;

    static constexpr int MAX_TOOL_ITERATIONS = 5;
};

} // namespace core
