// src/LLMMessageHandler.cpp
#include "core/LLMMessageHandler.h"
#include "core/RAGMemory.h"
#include "event/Event.h"
#include "telegram/ITelegramClient.h"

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
    std::shared_ptr<common::UserOutput> userOutput,
    std::shared_ptr<SelfModelManager> selfModel,
    int updateAfterNResponses,
    bool rebuildIntentCache,
    std::shared_ptr<core::RAGMemory> ragMemory,
    std::shared_ptr<telegram::ITelegramClient> client)
    : openAI_(std::move(openAI))
    , logger_(std::move(logger))
    , userOutput_(std::move(userOutput))
    , systemPrompt_(systemPrompt)
    , maxHistoryTokens_(maxHistoryTokens)
    , historyDir_("../data/chats")
    , toolRegistry_(std::move(toolRegistry))
    , selfModel_(std::move(selfModel))
    , updateAfterNResponses_(updateAfterNResponses)
    , workingMemory_(std::make_shared<WorkingMemory>(historyDir_, logger_))
    , ragMemory_(std::move(ragMemory))
    , client_(std::move(client)) {

    std::filesystem::create_directories(historyDir_);
    std::filesystem::create_directories("../cache");
}

// ========== Вспомогательные приватные методы ==========


// Загрузка рабочей памяти при входе в диалог
void LLMMessageHandler::ensureWorkingMemoryLoaded(int64_t chatId) {
    if (loadedChats_.find(chatId) != loadedChats_.end()) return;
    workingMemory_->load_memory(chatId);
    loadedChats_.insert(chatId);
    if (logger_) logger_->error("Working memory loaded for chat " + std::to_string(chatId));
}

// Извлечение и валидация данных из события.
// Возвращает std::nullopt если событие не типа TelegramMessage.
std::optional<LLMMessageHandler::ExtractedMessage> LLMMessageHandler::extractMessageData(const event::Event& event) {
    const auto* msg = std::get_if<event::TelegramMessage>(&event.payload);
    if (!msg) {
        logger_->debug("LLMMessageHandler: non-Telegram event, ignoring");
        return std::nullopt;
    }
    logger_->info("LLM request from chat " + std::to_string(msg->chatId) + ": " + msg->text);
    logger_->info("[RAGMemory] handler ragMemory_ alive=" + std::to_string(ragMemory_.use_count() > 0));

    if (userOutput_) {
        userOutput_->onMessageReceived(msg->text, msg->chatId);
        userOutput_->onThinkingStart();
    }

    return ExtractedMessage{msg->chatId, msg->text};
}

// Обработка команды /consolidate (возвращает ответ пользователю)
std::string LLMMessageHandler::handleConsolidationCommand(int64_t chatId) {
    if (ragMemory_) {
        logger_->info("RAGMemory: Manual consolidation requested by chat " + std::to_string(chatId));
        ragMemory_->consolidate_now();
        std::string response = "Запущена консолидация памяти...";
        if (userOutput_) userOutput_->onReplySent(response);
        return response;
    } else {
        std::string response = "RAG-память не инициализирована.";
        if (userOutput_) userOutput_->onReplySent(response);
        return response;
    }
}

// Подготовка к диалогу: обновление рабочей памяти, добавление сообщения пользователя в историю
void LLMMessageHandler::prepareUserMessage(int64_t chatId, const std::string& userText,
                                           std::vector<IOpenAIChat::Message>& history) {
    ensureWorkingMemoryLoaded(chatId);
    workingMemory_->update_on_user_message(chatId, userText);

    auto& hist = getHistory(chatId);   // ленивая загрузка
    hist.push_back({IOpenAIChat::Role::User, userText, ""});
    trimHistoryByTokens(hist);
    saveHistoryForUser(chatId, hist);

    // Копируем для рабочей сессии (чтобы не сохранять промежуточные tool-состояния)
    history = hist;
}

// Сборка финального системного промпта: базовая часть + контекст рабочей памяти + RAG
std::string LLMMessageHandler::buildSystemPrompt(int64_t chatId, const std::string& userText) {
    std::string chatTitle = client_->getChat(chatId).get().title;
    std::string sysPrompt = "**Current chat ID = " + std::to_string(chatId) + "current chatTitle = " + chatTitle + "**\n";
    std::cout << "\n\n" + sysPrompt << "\n\n";

    sysPrompt += workingMemory_->compile_memory_to_instructions(chatId, systemPrompt_, selfModel_, userOutput_, logger_);
    logger_->debug("[LLM] Chat " + std::to_string(chatId) + " system prompt size: " +
                   std::to_string(sysPrompt.size()) + " chars, tokens: ~" +
                   std::to_string(sysPrompt.size() / 3));

    // Добавление релевантных блоков из долговременной памяти
    if (ragMemory_) {
        core::RetrieveParams params;
        params.chatId = chatId;
        params.topK = 4;
        auto relevantBlocks = ragMemory_->retrieve(userText, params);
        if (!relevantBlocks.empty()) {
            std::string ragContext = "\n\n--- Контекст из долговременной памяти ---\n";
            for (const auto& block : relevantBlocks) {
                auto tp = std::chrono::system_clock::time_point(std::chrono::seconds(block.timestamp));
                std::time_t tt = std::chrono::system_clock::to_time_t(tp);
                char buffer[80];
                std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", std::localtime(&tt));
                std::string date_str(buffer);

                ragContext += "[ID:" + std::to_string(block.id) + "; ChatId: " + std::to_string(chatId) + "; Дата и время разговора: " + date_str + "] " + block.text + "\n";
            }
            ragContext += "--- Конец контекста ---\n";
            sysPrompt += ragContext;
            logger_->debug("[RAGMemory] Retrieved " + std::to_string(relevantBlocks.size()) +
                           " relevant blocks for chat " + std::to_string(chatId));
            userOutput_->printGrey("[RAGMemory] Raya remembered:" + ragContext, userOutput_->fromString("deep"));
        }
    }
    return sysPrompt;
}

// Выполнение инструментальных вызовов, полученных от LLM.
// Добавляет в history сообщения ассистента и tool-результаты, обрезает историю.
void LLMMessageHandler::executeToolCalls(int64_t chatId,
                                         const std::vector<IOpenAIChat::ToolCall>& toolCalls,
                                         std::vector<IOpenAIChat::Message>& history) {
    // Добавляем сообщение ассистента с tool_calls
    IOpenAIChat::Message assistantMsg;
    assistantMsg.role = IOpenAIChat::Role::Assistant;
    assistantMsg.content = "Calling tools...";
    assistantMsg.tool_calls = toolCalls;
    history.push_back(assistantMsg);

    for (const auto& tc : toolCalls) {
        std::string toolResult;
        std::string errorMessage;

        // Специальная обработка update_state – обновление WorkingMemory напрямую
        if (tc.function_name == "update_state") {
            try {
                nlohmann::json state = nlohmann::json::parse(tc.arguments.dump());
                workingMemory_->update_from_state(chatId, state);
                toolResult = "ok";
                logger_->debug("[StateUpdate] chat " + std::to_string(chatId) +
                               " state updated via tool");
            } catch (const std::exception& e) {
                errorMessage = std::string("Invalid state JSON: ") + e.what();
                toolResult = "Error: " + errorMessage;
            }
        } else {
            toolResult = toolRegistry_->executeTool(tc.function_name, tc.arguments.dump(), errorMessage);
            if (errorMessage.empty()) {
                logger_->debug("Tool " + tc.function_name + " executed successfully");
            } else {
                logger_->error("Tool execution error: " + errorMessage);
            }
        }

        if (userOutput_) {
            userOutput_->onToolCall(tc.function_name, tc.arguments.dump());
            userOutput_->onToolResult(toolResult);
        }

        history.push_back({IOpenAIChat::Role::Tool, toolResult, tc.id});
    }

    trimHistoryByTokens(history);
}

// Обработка финального текстового ответа LLM (без tool calls).
// Обновляет полную историю чата, выводит ответ, сохраняет в RAG и рабочую память,
// при необходимости запускает обновление само-модели.
std::string LLMMessageHandler::processFinalAnswer(int64_t chatId,
                                                  const std::string& userText,
                                                  const std::string& answer,
                                                  std::vector<IOpenAIChat::Message>& fullHistory) {
    // Сохраняем ответ в полную историю
    fullHistory.push_back({IOpenAIChat::Role::Assistant, answer, ""});
    trimHistoryByTokens(fullHistory);
    saveHistoryForUser(chatId, fullHistory);

    // Пользовательский вывод
    if (userOutput_) {
        userOutput_->onReplySent(answer);
    }

    // Обновление полей диалога
    workingMemory_->update_on_agent_response(chatId, answer, userText);

    // Сохранение в RAG
    if (ragMemory_) {
        logger_->info("[RAGMemory] Saving conversation block for chat " + std::to_string(chatId));
        std::string combined = "[USER-" + std::to_string(chatId) + "]: " + userText + "\n\n[AGENT]: " + answer;
        core::MemoryBlock block;
        block.text = combined;
        block.chatId = chatId;
        block.tags = {"conversation", "current_topic"};
        block.importance = 0.8;
        block.timestamp = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        ragMemory_->store(block);
    }

    // Проверка обновления само-модели
    if (selfModel_ && updateAfterNResponses_ > 0) {
        responseCount_++;
        if (responseCount_ >= updateAfterNResponses_) {
            logger_->info("Triggering self-model update after " + std::to_string(responseCount_) + " responses");
            if (userOutput_) {
                userOutput_->onThinkingStart();
                userOutput_->onThought("Updating self-model...");
            }
            selfModel_->update(fullHistory, openAI_, logger_, userOutput_);
            responseCount_ = 0;
        }
    }

    // Передаём владение агенту и сохраняем рабочую память
    workingMemory_->set_turn_ownership_agent(chatId);
    workingMemory_->save_memory(chatId);
    logger_->debug("[WorkingMemory] chat " + std::to_string(chatId) + " turn_ownership = agent");

    return answer;
}

// Обработка ошибки при превышении лимита итераций – сохраняет контекст и возвращает сообщение об ошибке
std::string LLMMessageHandler::handleMaxIterationsExceeded(int64_t chatId,
                                                           const std::string& userText) {
    logger_->error("Max tool iterations exceeded (" + std::to_string(MAX_TOOL_ITERATIONS) + ")");
    std::string errorMsg = "Извините, произошла ошибка при обработке запроса. Попробуйте позже.";
    if (userOutput_) {
        userOutput_->onThinkingError("Max tool iterations exceeded");
        userOutput_->onReplySent(errorMsg);
    }

    // Сохраняем ошибочный путь в RAG
    if (ragMemory_) {
        std::string combined = "[USER]: " + userText + "\n\n[AGENT]: " + errorMsg;
        core::MemoryBlock block;
        block.text = combined;
        block.chatId = chatId;
        block.tags = {"conversation", "error_path"};
        block.importance = 0.5;
        block.timestamp = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        ragMemory_->store(block);
    }

    // Сохраняем рабочую память даже при ошибке
    workingMemory_->set_turn_ownership_agent(chatId);
    workingMemory_->save_memory(chatId);
    logger_->debug("[WorkingMemory] chat " + std::to_string(chatId) +
                   " turn_ownership = agent (error path)");

    return errorMsg;
}

// ========== Основной публичный метод для массива сообщений (асинхронно) ==========

std::future<std::string> LLMMessageHandler::handleBatchAsync(int64_t chatId, 
                                                              const std::vector<std::string>& messages,
                                                              const std::vector<int64_t>& messageIds) {
    return std::async(std::launch::async, [this, chatId, messages, messageIds]() -> std::string {
        if (messages.empty()) {
            logger_->debug("LLMMessageHandler::handleBatchAsync called with empty messages");
            return "";
        }

        // Объединяем все сообщения в одно (разделитель — новая строка)
        std::string combinedText;
        for (size_t i = 0; i < messages.size(); ++i) {
            if (i > 0) combinedText += "\n\n";
            combinedText += messages[i];
        }

        logger_->info("LLMMessageHandler::handleBatchAsync: processing " + 
                      std::to_string(messages.size()) + " messages for chat " + 
                      std::to_string(chatId));

        // Создаём временное событие для обработки через существующую логику
        event::TelegramMessage tempMsg{chatId, messageIds.empty() ? 0 : messageIds[0], combinedText};
        event::Event ev(event::EventPriority::Normal, "telegram_batch", std::move(tempMsg));

        // Переиспользуем существующий handle
        return handle(ev);
    });
}

// ========== Основной публичный метод ==========

std::string LLMMessageHandler::handle(const event::Event& event) {
    // 1. Валидация и извлечение данных
    auto extracted = extractMessageData(event);
    if (!extracted) return "";

    const int64_t chatId = extracted->chatId;
    const std::string userText = extracted->userText;

    // 2. Команда консолидации (быстрый выход)
    if (userText == "/consolidate") {
        return handleConsolidationCommand(chatId);
    }

    // 3. Подготовка сообщения и рабочей истории
    std::vector<IOpenAIChat::Message> tempHistory;
    prepareUserMessage(chatId, userText, tempHistory);
    auto& fullHistory = getHistory(chatId);  // ссылка на сохраняемую историю

    // 4. Основной цикл взаимодействия с LLM
    int iterations = 0;
    while (iterations < MAX_TOOL_ITERATIONS) {
        // 4.1 Сборка системного промпта
        std::string sysPrompt = buildSystemPrompt(chatId, userText);

        // 4.2 Вызов LLM с замером времени
        auto start = std::chrono::steady_clock::now();
        auto response = openAI_->chat({sysPrompt, tempHistory}, toolRegistry_->getLLMTools());
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start);

        if (userOutput_) {
            userOutput_->onThinkingDone(elapsed.count() / 1000.0);
        }

        // 4.3 Ветка инструментальных вызовов
        if (response.has_tool_calls()) {
            // (сохранён оригинальный код проверки, хотя он выглядит избыточным)
            bool hasValidToolCalls = false;
            for (const auto& tc : response.tool_calls) {
                bool found = false;
                for (int i = static_cast<int>(tempHistory.size()) - 1; i >= 0; --i) {
                    if (tempHistory[i].role == IOpenAIChat::Role::Assistant &&
                        !tempHistory[i].tool_call_id.empty()) {
                        if (!tc.id.empty()) {
                            found = true;
                            break;
                        }
                    }
                }
                if (!found && !tc.id.empty()) {
                    hasValidToolCalls = true;
                }
            }
            if (!hasValidToolCalls && response.tool_calls.empty()) {
                logger_->warn("LLM returned empty tool_calls - ignoring, using text response");
            }

            executeToolCalls(chatId, response.tool_calls, tempHistory);
            iterations++;
            continue;
        }

        // 4.4 Финальный текстовый ответ
        if (!response.content.empty()) {
            return processFinalAnswer(chatId, userText, response.content, fullHistory);
        }

        // 4.5 Пустой ответ – повтор
        logger_->warn("Empty response from LLM, retrying...");
        iterations++;
    }

    // 5. Исчерпан лимит итераций
    return handleMaxIterationsExceeded(chatId, userText);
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
