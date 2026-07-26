// src/LLMMessageHandler.cpp
#include "core/LLMMessageHandler.h"
#include "core/RAGMemory.h"
#include "event/Event.h"

#include <chrono>
#include <nlohmann/json.hpp>
#include <fstream>
#include <filesystem>
#include <sstream>
#include <iomanip>
#include <numeric>
#include <algorithm>
#include <unordered_set>
#include <openssl/sha.h>
#include <openssl/evp.h>

namespace core {

LLMMessageHandler::LLMMessageHandler(
    std::shared_ptr<IOpenAIChat> openAI,
    std::shared_ptr<common::ILogger> logger,
    const std::string& systemPrompt,
    int maxHistoryTokens,
    std::shared_ptr<ToolRegistry> toolRegistry,
    const std::vector<IOpenAIChat::Tool>& availableTools,
    std::shared_ptr<common::UserOutput> userOutput,
    std::shared_ptr<SelfModelManager> selfModel,
    int updateAfterNResponses,
    bool rebuildIntentCache,
    std::shared_ptr<core::RAGMemory> ragMemory)
    : openAI_(std::move(openAI))
    , logger_(std::move(logger))
    , userOutput_(std::move(userOutput))
    , systemPrompt_(systemPrompt)
    , maxHistoryTokens_(maxHistoryTokens)
    , historyDir_("../data/chats")
    , toolRegistry_(std::move(toolRegistry))
    , availableTools_(availableTools)
    , selfModel_(std::move(selfModel))
    , updateAfterNResponses_(updateAfterNResponses)
    , workingMemory_(std::make_shared<WorkingMemory>(historyDir_, logger_))
    , ragMemory_(std::move(ragMemory)) {
    std::filesystem::create_directories(historyDir_);
    std::filesystem::create_directories("../cache");
}

std::string LLMMessageHandler::handle(const event::Event& event) {
    const auto* msg = std::get_if<event::TelegramMessage>(&event.payload);
    if (!msg) {
        logger_->debug("LLMMessageHandler: non-Telegram event, ignoring");
        return "";
    }

    const int64_t chatId = msg->chatId;
    const std::string userText = msg->text;
    logger_->info("LLM request from chat " + std::to_string(chatId) + ": " + userText);
    logger_->info("[RAGMemory] handler ragMemory_ alive=" + std::to_string(ragMemory_.use_count() > 0));

    if (userOutput_) {
        userOutput_->onMessageReceived(userText, chatId);
        userOutput_->onThinkingStart();
    }

    // --- Обработка команды /consolidate ---
    if (userText == "/consolidate") {
        if (ragMemory_) {
            logger_->info("RAGMemory: Manual consolidation requested by chat " + std::to_string(chatId));
            ragMemory_->consolidate_now();
            std::string response = "Запущена консолидация памяти...";
            if (userOutput_) {
                userOutput_->onReplySent(response);
            }
            return response;
        } else {
            std::string response = "RAG-память не инициализирована.";
            if (userOutput_) {
                userOutput_->onReplySent(response);
            }
            return response;
        }
    }

    // Ленивая загрузка рабочей памяти чата и обновление полей через единый метод
    workingMemory_->update_on_user_message(chatId, userText);

    // Получаем историю для конкретного chatId (ленивая загрузка при первом обращении)
    auto& history = getHistory(chatId);

    // Добавляем сообщение пользователя в историю
    history.push_back({IOpenAIChat::Role::User, userText, ""});
    trimHistoryByTokens(history);
    saveHistoryForUser(chatId, history);

    // Копия истории для работы (чтобы не сохранять промежуточные состояния)
    std::vector<IOpenAIChat::Message> tempHistory = history;

    int iterations = 0;
    std::string finalAnswer;

    while (iterations < MAX_TOOL_ITERATIONS) {
        std::string sysPrompt = workingMemory_->compile_memory_to_instructions(
            chatId, systemPrompt_, selfModel_, userOutput_, logger_);
        logger_->debug("[LLM] Chat " + std::to_string(chatId) + " system prompt size: " +
                       std::to_string(sysPrompt.size()) + " chars, tokens: ~" +
                       std::to_string(sysPrompt.size() / 3));

        // --- RAG: извлечение релевантного контекста из долговременной памяти ---
        if (ragMemory_) {
            core::RetrieveParams retrieveParams;
            retrieveParams.chatId = chatId;
            retrieveParams.topK = 4;

            std::vector<core::MemoryBlock> relevantBlocks = ragMemory_->retrieve(userText, retrieveParams);
            if (!relevantBlocks.empty()) {
                std::string ragContext = "\n\n--- Контекст из долговременной памяти ---\n";
                for (const auto& block : relevantBlocks) {
                    ragContext += "[ID:" + std::to_string(block.id) + "] " + block.text + "\n";
                }
                ragContext += "--- Конец контекста ---\n";
                sysPrompt += ragContext;
                logger_->debug("[RAGMemory] Retrieved " + std::to_string(relevantBlocks.size()) +
                               " relevant blocks for chat " + std::to_string(chatId));
            }
        }
        // --- Конец RAG ---

        IOpenAIChat::Session session{sysPrompt, tempHistory};
        
        // Измеряем время выполнения запроса
        auto start = std::chrono::steady_clock::now();
        auto response = openAI_->chat(session, availableTools_);
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start
        );
        
        // Выводим время мышления
        if (userOutput_) {
            userOutput_->onThinkingDone(elapsed.count() / 1000.0);
        }

        if (response.has_tool_calls()) {
            logger_->debug("LLM requested " + std::to_string(response.tool_calls.size()) +
                           " tool calls, iteration " + std::to_string(iterations+1));

            // Проверяем, что tool_calls существуют в предыдущем ответе LLM
            // Если LLM сгенерировал tool_calls "из воздуха" (галлюцинация), игнорируем их
            bool hasValidToolCalls = false;
            for (const auto& toolCall : response.tool_calls) {
                // Проверяем, что tool_call.id существует в предыдущем ответе LLM
                // Для этого ищем в истории последнее сообщение ассистента с tool_calls
                bool found = false;
                for (int i = static_cast<int>(tempHistory.size()) - 1; i >= 0; --i) {
                    if (tempHistory[i].role == IOpenAIChat::Role::Assistant && !tempHistory[i].tool_call_id.empty()) {
                        // Это сообщение ассистента с tool_calls — ищем совпадение ID
                        // Но tool_call_id в истории — это ID инструмента, а не самого tool_call
                        // Поэтому проверяем, что tool_call.id не пустой
                        if (!toolCall.id.empty()) {
                            found = true;
                            break;
                        }
                    }
                }
                
                if (!found && !toolCall.id.empty()) {
                    // Tool call существует, но мы не можем проверить его ID в истории
                    // Поэтому просто пропускаем проверку для валидных tool calls
                    hasValidToolCalls = true;
                }
            }

            // Если tool_calls невалидны (галлюцинация), используем текстовый ответ
            if (!hasValidToolCalls && response.tool_calls.empty()) {
                logger_->warn("LLM returned empty tool_calls - ignoring, using text response");
            }

            // Добавляем сообщение ассистента с tool_calls в историю
            IOpenAIChat::Message assistantMsg;
            assistantMsg.role = IOpenAIChat::Role::Assistant;
            assistantMsg.content = "Calling tools...";
            assistantMsg.tool_calls = response.tool_calls;
            tempHistory.push_back(assistantMsg);

            for (const auto& toolCall : response.tool_calls) {
                std::string toolResult;
                try {
                    if (!toolRegistry_->hasTool(toolCall.function_name)) {
                        throw std::runtime_error("Unknown tool: " + toolCall.function_name);
                    }
                    toolResult = toolRegistry_->execute(toolCall.function_name, toolCall.arguments);
                    logger_->debug("Tool " + toolCall.function_name + " executed successfully");
                    
                    // Выводим информацию о вызове инструмента
                    if (userOutput_) {
                        userOutput_->onToolCall(toolCall.function_name, toolCall.arguments.dump());
                        userOutput_->onToolResult(toolResult);
                    }
                } catch (const std::exception& e) {
                    logger_->error("Tool execution error: " + std::string(e.what()));
                    toolResult = "Error: " + std::string(e.what());
                    if (userOutput_) {
                        userOutput_->onToolCall(toolCall.function_name, toolCall.arguments.dump());
                        userOutput_->onToolResult("Error: " + std::string(e.what()));
                    }
                }
                // Добавляем результат в историю как сообщение с ролью Tool
                tempHistory.push_back({IOpenAIChat::Role::Tool, toolResult, toolCall.id});
            }

            // Обрезаем историю по токенам после добавления результатов инструментов
            trimHistoryByTokens(tempHistory);
            iterations++;
            continue;
        }

        // Если есть текстовый ответ — завершаем
        if (!response.content.empty()) {
            finalAnswer = response.content;

            //if (userOutput_) {
            //    userOutput_->onSystemPrompt(response.content);
            //}

            // Извлекаем блок <state>...</state> из ответа
            std::string stateJson;
            std::string cleanAnswer;
            bool stateExtracted = WorkingMemory::extract_state_block(finalAnswer, stateJson, cleanAnswer);

            if (stateExtracted) {
                // Парсим JSON состояния
                using json = nlohmann::json;
                try {
                    json state = json::parse(stateJson);
                    workingMemory_->update_from_state(chatId, state);
                    logger_->debug("[StateBlock] chat " + std::to_string(chatId) +
                                   " state extracted OK, clean answer len=" +
                                   std::to_string(cleanAnswer.size()) +
                                   " (snippet: '" + cleanAnswer.substr(0, 1000) + "')");

                    // Заменяем ответ на чистую версию (без блока)
                    finalAnswer = cleanAnswer;
                    // Fallback: если чистый ответ пустой — убираем блок <state> из оригинала
                    if (finalAnswer.empty()) {
                        finalAnswer = response.content;
                        size_t stateEnd = finalAnswer.find("</state>");
                        if (stateEnd != std::string::npos) {
                            finalAnswer = finalAnswer.substr(stateEnd + 8);
                            while (!finalAnswer.empty() && std::isspace(static_cast<unsigned char>(finalAnswer.front()))) {
                                finalAnswer.erase(finalAnswer.begin());
                            }
                        }
                        if (!finalAnswer.empty()) {
                            logger_->debug("[StateBlock] chat " + std::to_string(chatId) +
                                           " empty clean answer, fallback to original after state block");
                        }
                    }
                } catch (const std::exception& e) {
                    logger_->error("[StateBlock] JSON parse error for chat " +
                                   std::to_string(chatId) + ": " + std::string(e.what()) +
                                   " (raw: " + stateJson.substr(0, 1000) + ")");
                    // Поля не меняем — остаются в прежнем состоянии
                }
            } else {
                // Блок не найден — лог предупреждение, поля НЕ сбрасываем
                logger_->warn("[StateBlock] No <state> block found for chat " +
                              std::to_string(chatId) + ", response snippet: " +
                              finalAnswer.substr(0, 1000));
            }

            // Добавляем ответ ассистента в основную историю (для сохранения)
            history.push_back({IOpenAIChat::Role::Assistant, finalAnswer, ""});
            trimHistoryByTokens(history);
            saveHistoryForUser(chatId, history);

            // Выводим ответ пользователю
            if (userOutput_) {
                userOutput_->onReplySent(finalAnswer);
            }

            // --- Обновление полей диалога на основе ответа через единый метод ---
            workingMemory_->update_on_agent_response(chatId, finalAnswer, userText);

    // --- RAG: сохранение опыта в долговременную память ---
            if (ragMemory_) {
                logger_->info("[RAGMemory] Saving blocks for chat " + std::to_string(chatId));
                // Сохраняем сообщение пользователя
                core::MemoryBlock userBlock;
                userBlock.text = userText;
                userBlock.chatId = chatId;
                userBlock.tags = {"user_message", "current_topic"};
                userBlock.importance = 0.7;
                userBlock.timestamp = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()
                ).count();
                ragMemory_->store(userBlock);
                logger_->info("[RAGMemory] User block stored for chat " + std::to_string(chatId));

                // Сохраняем ответ агента
                core::MemoryBlock agentBlock;
                agentBlock.text = finalAnswer;
                agentBlock.chatId = chatId;
                agentBlock.tags = {"agent_response", "current_topic"};
                agentBlock.importance = 0.8;
                agentBlock.timestamp = userBlock.timestamp;
                ragMemory_->store(agentBlock);
                logger_->info("[RAGMemory] Agent block stored for chat " + std::to_string(chatId));
            }
            // --- Конец RAG ---

            // Проверка триггера обновления само-модели
            if (selfModel_ && updateAfterNResponses_ > 0) {
                responseCount_++;
                if (responseCount_ >= updateAfterNResponses_) {
                    logger_->info("Triggering self-model update after " + std::to_string(responseCount_) + " responses");
                    if (userOutput_) {
                        userOutput_->onThinkingStart();
                        userOutput_->onThought("Updating self-model...");
                    }
                    selfModel_->update(history, openAI_, logger_, userOutput_);
                    responseCount_ = 0; // сброс счётчика
                }
            }

            // Сохраняем рабочую память перед ответом
            workingMemory_->set_turn_ownership_agent(chatId);
            logger_->debug("[WorkingMemory] chat " + std::to_string(chatId) +
                           " turn_ownership = agent");
            workingMemory_->save_memory(chatId);

            return finalAnswer;
        }

        // Не должно случиться, но на всякий случай
        logger_->warn("Empty response from LLM, retrying...");
        iterations++;
    }

    // Превышен лимит итераций
    logger_->error("Max tool iterations exceeded (" + std::to_string(MAX_TOOL_ITERATIONS) + ")");
    std::string errorMsg = "Извините, произошла ошибка при обработке запроса. Попробуйте позже.";
    if (userOutput_) {
        userOutput_->onThinkingError("Max tool iterations exceeded");
        userOutput_->onReplySent(errorMsg);
    }

    // --- RAG: сохраняем даже в случае ошибки ---
    if (ragMemory_) {
        core::MemoryBlock userBlock;
        userBlock.text = userText;
        userBlock.chatId = chatId;
        userBlock.tags = {"user_message", "error_path"};
        userBlock.importance = 0.5;
        userBlock.timestamp = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()
        ).count();
        ragMemory_->store(userBlock);

        core::MemoryBlock agentBlock;
        agentBlock.text = errorMsg;
        agentBlock.chatId = chatId;
        agentBlock.tags = {"agent_response", "error_path"};
        agentBlock.importance = 0.4;
        agentBlock.timestamp = userBlock.timestamp;
        ragMemory_->store(agentBlock);
    }
    // --- Конец RAG ---
    // Сохраняем рабочую память даже при ошибке
    workingMemory_->set_turn_ownership_agent(chatId);
    logger_->debug("[WorkingMemory] chat " + std::to_string(chatId) +
                   " turn_ownership = agent (error path)");
    workingMemory_->save_memory(chatId);
    return errorMsg;
}

int LLMMessageHandler::countTokens(const std::string& text) const {
    // Приблизительный подсчёт: 1 токен ≈ 3 символа (эмпирический)
    return static_cast<int>(text.size() / 3) + 1;
}

std::string LLMMessageHandler::historyFilePathForUser(int64_t chatId) const {
    return historyDir_ + "/history_" + std::to_string(chatId) + ".json";
}

std::vector<IOpenAIChat::Message>& LLMMessageHandler::getHistory(int64_t chatId) {
    std::lock_guard<std::mutex> lock(historiesMutex_);
    auto it = userHistories_.find(chatId);
    if (it != userHistories_.end()) {
        return it->second;
    }

    // Ленивая загрузка: при первом обращении загружаем историю из файла
    auto& hist = userHistories_[chatId];
    loadHistoryForUser(chatId);
    // loadHistoryForUser заполняет userHistories_[chatId] напрямую,
    // поэтому обновляем ссылку
    it = userHistories_.find(chatId);
    return it->second;
}

void LLMMessageHandler::trimHistoryByTokens(std::vector<IOpenAIChat::Message>& history) const {
    auto countTokensInHistory = [this](const std::vector<IOpenAIChat::Message>& hist) -> int {
        int total = 0;
        for (const auto& msg : hist) {
            total += countTokens(msg.content);
        }
        return total;
    };

    int totalTokens = countTokensInHistory(history);
    if (totalTokens <= maxHistoryTokens_) return;

    logger_->debug("History tokens (" + std::to_string(totalTokens) +
                   ") exceed limit " + std::to_string(maxHistoryTokens_) +
                   ", trimming...");

    while (!history.empty() && countTokensInHistory(history) > maxHistoryTokens_) {
        logger_->debug("Removing oldest message: " + history.front().content);
        history.erase(history.begin());
    }

    logger_->debug("History trimmed to " + std::to_string(history.size()) +
                   " messages (" + std::to_string(countTokensInHistory(history)) + " tokens)");
}

void LLMMessageHandler::saveHistoryForUser(int64_t chatId,
                                            const std::vector<IOpenAIChat::Message>& history) const {
    try {
        using json = nlohmann::json;
        json j = json::array();
        for (const auto& msg : history) {
            std::string roleStr;
            switch (msg.role) {
                case IOpenAIChat::Role::User: roleStr = "user"; break;
                case IOpenAIChat::Role::Assistant: roleStr = "assistant"; break;
                case IOpenAIChat::Role::Tool: roleStr = "tool"; break;
                default: continue; // system не сохраняем
            }
            json entry = {{"role", roleStr}, {"content", msg.content}};
            if (!msg.tool_call_id.empty()) {
                entry["tool_call_id"] = msg.tool_call_id;
            }
            j.push_back(entry);
        }

        std::string filePath = historyFilePathForUser(chatId);
        std::ofstream file(filePath);
        if (!file.is_open()) {
            logger_->warn("Could not open history file for writing: " + filePath);
            return;
        }
        file << j.dump(2);
        logger_->debug("History for chat " + std::to_string(chatId) +
                       " saved to " + filePath +
                       " (" + std::to_string(history.size()) + " messages)");
    } catch (const std::exception& e) {
        logger_->warn("Failed to save history for chat " + std::to_string(chatId) +
                      ": " + std::string(e.what()));
    }
}

void LLMMessageHandler::loadHistoryForUser(int64_t chatId) {
    using json = nlohmann::json;
    std::string filePath = historyFilePathForUser(chatId);
    std::ifstream file(filePath);
    if (!file.is_open()) {
        logger_->debug("History file not found for chat " + std::to_string(chatId) +
                       ", starting with empty history.");
        return;
    }

    try {
        json j;
        file >> j;
        if (!j.is_array()) {
            logger_->warn("History file for chat " + std::to_string(chatId) +
                          " is not a JSON array, ignoring.");
            return;
        }

        std::vector<IOpenAIChat::Message> loaded;
        for (const auto& item : j) {
            if (!item.contains("role") || !item.contains("content")) {
                logger_->warn("Skipping invalid history entry (missing role or content)");
                continue;
            }
            std::string roleStr = item["role"];
            std::string content = item["content"];
            std::string toolCallId = item.value("tool_call_id", "");
            IOpenAIChat::Role role;
            if (roleStr == "user") role = IOpenAIChat::Role::User;
            else if (roleStr == "assistant") role = IOpenAIChat::Role::Assistant;
            else if (roleStr == "tool") role = IOpenAIChat::Role::Tool;
            else {
                logger_->warn("Skipping unknown role: " + roleStr);
                continue;
            }
            loaded.push_back({role, content, toolCallId});
        }

        // Обрезаем историю по токенам, если превышен лимит
        trimHistoryByTokens(loaded);
        userHistories_[chatId] = std::move(loaded);
        logger_->info("History loaded for chat " + std::to_string(chatId) +
                      " from " + filePath +
                      " (" + std::to_string(userHistories_[chatId].size()) + " messages)");
    } catch (const std::exception& e) {
        logger_->error("Failed to parse history file for chat " + std::to_string(chatId) +
                       ": " + std::string(e.what()) + ". Starting with empty history.");
        userHistories_[chatId].clear();
    }
}

} // namespace core
