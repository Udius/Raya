#pragma once
#include "core/IMessageHandler.h"
#include "IOpenAIChat.h"
#include "common/ILogger.h"
#include "common/UserOutput.h"
#include "core/SelfModelManager.h"
#include "core/WorkingMemory.h"
#include "EmbeddingClient.h"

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
        std::shared_ptr<EmbeddingClient> embeddingClient = nullptr,
        int updateAfterNResponses = 5,
        bool rebuildIntentCache = false
    );
    std::string handle(const event::Event& event) override;

private:
    // Подсчёт токенов и обрезка истории
    int countTokens(const std::string& text) const;
    void trimHistoryByTokens(std::vector<IOpenAIChat::Message>& history) const;

    // Управление историей для конкретного chatId
    std::vector<IOpenAIChat::Message>& getHistory(int64_t chatId);
    void saveHistoryForUser(int64_t chatId, const std::vector<IOpenAIChat::Message>& history) const;
    void loadHistoryForUser(int64_t chatId);

    std::string historyFilePathForUser(int64_t chatId) const;

    // Управление рабочей памятью
    WorkingMemory& getWorkingMemory(int64_t chatId);
    void saveWorkingMemory(int64_t chatId) const;
    void loadWorkingMemory(int64_t chatId);
    std::string workingMemoryFilePath(int64_t chatId) const;

private:
    // Внутренний метод сериализации (без блокировки мьютекса)
    void saveWorkingMemoryInternal(int64_t chatId, const WorkingMemory& mem) const;

    std::string buildSystemPrompt() const;

    // Поля
    std::shared_ptr<EmbeddingClient> embeddingClient_;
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

    // Рабочая память по чатам
    std::unordered_map<int64_t, WorkingMemory> workingMemories_;
    mutable std::mutex workingMemMutex_;

    // Вычисление дельты времени с последнего сообщения
    float compute_proximal_time_delta(int64_t chatId, WorkingMemory& mem);

    // Определение стиля последнего высказывания пользователя
    std::string determine_user_utterance_style(const std::string& text) const;

    // --- Интенция (эмбеддинговый классификатор) ---
    std::unordered_map<std::string, std::vector<float>> intentEmbeddings_;
    double intentThreshold_ = 0.7;
    bool rebuildIntentCache_ = false;
    void loadIntentExamples();
    void loadDefaultIntents();
    std::string computeSha256(const std::string& data) const;
    bool loadCacheFromFile();
    bool saveCacheToFile();
    double cosineSimilarity(const std::vector<float>& a, const std::vector<float>& b);
    std::string classifyIntent(const std::string& text);

    // --- Эвристики ---
    bool detectSarcasm(const std::string& text);
    double estimateCognitiveLoad(const std::string& text);

    // --- Извлечение состояния из ответа LLM ---
    bool extractStateBlock(const std::string& response, std::string& stateJson, std::string& cleanAnswer);
    void updateWorkingMemoryFromState(int64_t chatId, const nlohmann::json& state);

    static constexpr int MAX_TOOL_ITERATIONS = 5;
};

} // namespace core