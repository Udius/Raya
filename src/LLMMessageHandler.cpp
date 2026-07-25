// src/LLMMessageHandler.cpp
#include "core/LLMMessageHandler.h"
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
    std::shared_ptr<EmbeddingClient> embeddingClient,
    int updateAfterNResponses,
    bool rebuildIntentCache)
    : openAI_(std::move(openAI))
    , logger_(std::move(logger))
    , userOutput_(std::move(userOutput))
    , systemPrompt_(systemPrompt)
    , maxHistoryTokens_(maxHistoryTokens)
    , historyDir_("../data/chats")
    , toolRegistry_(std::move(toolRegistry))
    , availableTools_(availableTools)
    , selfModel_(std::move(selfModel))
    , embeddingClient_(std::move(embeddingClient))
    , updateAfterNResponses_(updateAfterNResponses)
    , rebuildIntentCache_(rebuildIntentCache)
    , workingMemory_(std::make_shared<WorkingMemory>(historyDir_, logger_)) {
    std::filesystem::create_directories(historyDir_);
    std::filesystem::create_directories("../cache");
    loadIntentExamples();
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
    if (userOutput_) {
        userOutput_->onMessageReceived(userText, chatId);
        userOutput_->onThinkingStart();
    }

    // Ленивая загрузка рабочей памяти чата
    auto& workingMem = workingMemory_->get_memory(chatId);
    logger_->debug("[WorkingMemory] chat " + std::to_string(chatId) + " working memory loaded");

    // Вычисляем proximal_time_delta
    workingMem.proximal_time_delta = workingMemory_->compute_proximal_time_delta(chatId, workingMem);
    logger_->debug("[WorkingMemory] chat " + std::to_string(chatId) +
                   " proximal_time_delta = " + std::to_string(workingMem.proximal_time_delta) + "s");

    // Устанавливаем turn_ownership = "user" (пользователь говорит)
    workingMem.turn_ownership = "user";
    logger_->debug("[WorkingMemory] chat " + std::to_string(chatId) + " turn_ownership = user");

    // Определяем стиль высказывания пользователя
    workingMem.proximal_triggers.last_user_utterance_style =
        determine_user_utterance_style(userText);
    logger_->debug("[WorkingMemory] chat " + std::to_string(chatId) +
                   " last_user_utterance_style = " + workingMem.proximal_triggers.last_user_utterance_style);

    // --- Интерпретация намерения пользователя ---
    workingMem.attributed_intent.user_immediate_goal = classifyIntent(userText);
    workingMem.tonal_homeostasis.sarcasm_risk_flag = detectSarcasm(userText);
    workingMem.attributed_intent.cognitive_load = static_cast<float>(estimateCognitiveLoad(userText));
    logger_->debug("[WorkingMemory] chat " + std::to_string(chatId) +
                   " intent=" + workingMem.attributed_intent.user_immediate_goal +
                   " sarcasm=" + std::to_string(workingMem.tonal_homeostasis.sarcasm_risk_flag) +
                   " cogLoad=" + std::to_string(workingMem.attributed_intent.cognitive_load));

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
        std::string sysPrompt = buildSystemPrompt(workingMem);
        logger_->debug("[LLM] Chat " + std::to_string(chatId) + " system prompt size: " +
                       std::to_string(sysPrompt.size()) + " chars, tokens: ~" +
                       std::to_string(sysPrompt.size() / 3));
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
            tempHistory.push_back({IOpenAIChat::Role::Assistant, "Calling tools...", ""});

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

            // --- Обновление полей диалога на основе ответа ---
            workingMem.self_confidence_estimate = estimateSelfConfidence(finalAnswer);
            workingMem.tonal_homeostasis.dialogue_temperature =
                estimateDialogueTemperature(finalAnswer, workingMem.tonal_homeostasis.dialogue_temperature);
            workingMem.next_action_plan.pending_communicative_act =
                estimatePendingCommunicativeAct(finalAnswer);
            workingMem.mirror_degree = estimateMirrorDegree(userText, finalAnswer);
            workingMem.repetition_guard = extractSignificantWords(finalAnswer);
            updateCommitmentsOnReply(
                workingMem.ongoing_commitments.pending_promises,
                workingMem.ongoing_commitments.pending,
                finalAnswer
            );

            logger_->debug("[DialogFields] chat " + std::to_string(chatId) +
                           " selfConf=" + std::to_string(workingMem.self_confidence_estimate) +
                           " temp=" + std::to_string(workingMem.tonal_homeostasis.dialogue_temperature) +
                           " act=" + workingMem.next_action_plan.pending_communicative_act +
                           " mirror=" + std::to_string(workingMem.mirror_degree) +
                           " repGuard=" + std::to_string(workingMem.repetition_guard.size()) +
                           " promises=" + std::to_string(workingMem.ongoing_commitments.pending_promises.size()) +
                           " pending=" + std::to_string(workingMem.ongoing_commitments.pending));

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
            workingMem.turn_ownership = "agent"; // Рая ответила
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
    // Сохраняем рабочую память даже при ошибке
    workingMem.turn_ownership = "agent"; // Рая ответила (даже ошибкой)
    logger_->debug("[WorkingMemory] chat " + std::to_string(chatId) +
                   " turn_ownership = agent (error path)");
    workingMemory_->save_memory(chatId);
    return errorMsg;
}

int LLMMessageHandler::countTokens(const std::string& text) const {
    // Приблизительный подсчёт: 1 токен ≈ 3 символа (эмпирический)
    return static_cast<int>(text.size() / 3) + 1;
}

std::string LLMMessageHandler::determine_user_utterance_style(const std::string& text) const {
    // Убираем ведущие/ведущие пробелы
    std::string trimmed = text;
    {
        size_t start = trimmed.find_first_not_of(" 	\n\r");
        size_t end = trimmed.find_last_not_of(" 	\n\r");
        if (start == std::string::npos) trimmed = "";
        else trimmed = trimmed.substr(start, end - start + 1);
    }

    // Определяем длину без пробелов
    size_t no_space_len = 0;
    for (char c : trimmed) {
        if (!std::isspace(static_cast<unsigned char>(c))) no_space_len++;
    }

    // Приоритет: emotional > question > long > short > formal > neutral

    // --- Emotional: !, !!!, смайлы, эмоциональные слова ---
    auto has_emotional_marker = [](const std::string& s) -> bool {
        // Множественные восклицательные знаки
        if (s.find("!!!") != std::string::npos) return true;
        // Текстовые смайлы
        if (s.find(":)") != std::string::npos || s.find(":-)") != std::string::npos ||
            s.find(":(") != std::string::npos || s.find(":-(") != std::string::npos) {
            return true;
        }
        // Эмоциональные слова
        static const char* emotional_words[] = {
            "круто", "ужасно", "невероятно", "отлично", "плохо", "великолепно",
            "ужас", "супер", "кошмар", "восхитительно", "прекрасно", "бесит",
            "злит", "рад", "грустно", "счастлив", "безумно", "огромно"
        };
        std::string lower = s;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        for (const auto* word : emotional_words) {
            if (lower.find(word) != std::string::npos) return true;
        }
        return false;
    };

    if (has_emotional_marker(trimmed)) return "emotional";

    // --- Question: заканчивается на ? или содержит вопросительное слово ---
    bool ends_with_question = false;
    {
        size_t last = trimmed.find_last_not_of(" 	\n\r");
        if (last != std::string::npos && trimmed[last] == '?') ends_with_question = true;
    }
    bool has_question_word = (trimmed.find("кто") != std::string::npos ||
                              trimmed.find("что") != std::string::npos ||
                              trimmed.find("где") != std::string::npos ||
                              trimmed.find("когда") != std::string::npos ||
                              trimmed.find("почему") != std::string::npos ||
                              trimmed.find("как") != std::string::npos ||
                              trimmed.find("какой") != std::string::npos ||
                              trimmed.find("какая") != std::string::npos ||
                              trimmed.find("который") != std::string::npos ||
                              trimmed.find("чья") != std::string::npos ||
                              trimmed.find("чьё") != std::string::npos ||
                              trimmed.find("чьи") != std::string::npos);
    if (ends_with_question || has_question_word) return "question";

    // --- Long: > 200 символов ---
    if (trimmed.size() > 200) return "long";

    // --- Short: < 20 символов без пробелов ---
    if (no_space_len < 20) return "short";

    // --- Formal: обращения по имени-отчеству, "уважаемый", "пожалуйста" и т.п. ---
    static const char* formal_words[] = {
        "уважаемый", "уважаемая", "пожалуйста", "благодарю", "спасибо",
        "господин", "госпожа", "с уважением", "здоровья вам"
    };
    {
        std::string lower = trimmed;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        for (const auto* word : formal_words) {
            if (lower.find(word) != std::string::npos) return "formal";
        }
        // Имен-отчество: три слова, первые два с большой буквы
        std::vector<std::string> words;
        {
            std::istringstream iss(trimmed);
            std::string w;
            while (iss >> w) words.push_back(w);
        }
        if (words.size() >= 3) {
            bool all_cap_camel = true;
            int cap_count = 0;
            for (const auto& w : words) {
                if (!w.empty() && std::isupper(static_cast<unsigned char>(w[0]))) {
                    cap_count++;
                } else {
                    all_cap_camel = false;
                    break;
                }
            }
            // Имя-Отчество-Фамилия или ФИО: хотя бы 2 слова с большой буквы, итого 3+ слова
            if (cap_count >= 2 && words.size() >= 3) return "formal";
        }
    }

    return "neutral";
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

// ======================== Интенция (эмбеддинговый классификатор) ========================

// --- SHA-256 ---
std::string LLMMessageHandler::computeSha256(const std::string& data) const {
    unsigned char hash[SHA256_DIGEST_LENGTH];
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (!ctx) return "";

    EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr);
    EVP_DigestUpdate(ctx, data.data(), data.size());
    unsigned int len = 0;
    EVP_DigestFinal_ex(ctx, hash, &len);
    EVP_MD_CTX_free(ctx);

    std::ostringstream oss;
    for (unsigned int i = 0; i < len; ++i) {
        oss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(hash[i]);
    }
    return oss.str();
}

// --- Кэш ---
bool LLMMessageHandler::loadCacheFromFile() {
    std::string cachePath = "../cache/intent_embeddings.json";
    std::ifstream file(cachePath);
    if (!file.is_open()) {
        logger_->debug("[IntentCache] Cache file not found");
        return false;
    }

    try {
        using json = nlohmann::json;
        json j;
        file >> j;

        if (!j.contains("embeddings") || !j["embeddings"].is_object()) {
            logger_->warn("[IntentCache] Cache file has no 'embeddings' section, rebuilding");
            return false;
        }

        // Загружаем эмбеддинги из кэша
        for (auto& [intentName, embArr] : j["embeddings"].items()) {
            if (!embArr.is_array() || embArr.empty()) continue;
            std::vector<float> emb;
            for (const auto& v : embArr) {
                emb.push_back(static_cast<float>(v.get<double>()));
            }
            intentEmbeddings_[intentName] = std::move(emb);
        }

        std::string version = j.value("version", "unknown");
        std::string ts = j.value("timestamp", "unknown");
        std::string ch = j.value("config_hash", "none");
        logger_->info("[IntentCache] Loaded from cache (version=" + version +
                      ", hash=" + ch.substr(0, 16) + "..., timestamp=" + ts +
                      ", intents=" + std::to_string(intentEmbeddings_.size()) + ")");
        return true;
    } catch (const std::exception& e) {
        logger_->warn("[IntentCache] Failed to parse cache file: " + std::string(e.what()) +
                      ", rebuilding");
        return false;
    }
}

bool LLMMessageHandler::saveCacheToFile() {
    std::string cachePath = "../cache/intent_embeddings.json";
    std::filesystem::create_directories("../cache");

    try {
        using json = nlohmann::json;
        json j;
        j["version"] = 1;

        // Читаем intents.json для хэширования
        std::string intentsPath = "../config/intents.json";
        std::ifstream intentsFile(intentsPath);
        if (intentsFile.is_open()) {
            std::stringstream buf;
            buf << intentsFile.rdbuf();
            j["config_hash"] = computeSha256(buf.str());
            intentsFile.close();
        } else {
            j["config_hash"] = "no_config_file";
        }

        // Текущее время
        auto now = std::chrono::system_clock::now();
        auto time_t = std::chrono::system_clock::to_time_t(now);
        std::tm tm = *std::gmtime(&time_t);
        char timeBuf[64];
        std::strftime(timeBuf, sizeof(timeBuf), "%Y-%m-%dT%H:%M:%SZ", &tm);
        j["timestamp"] = std::string(timeBuf);

        // Сохраняем эмбеддинги
        json embeddings = json::object();
        for (auto& [name, emb] : intentEmbeddings_) {
            json arr = json::array();
            for (float v : emb) {
                arr.push_back(static_cast<double>(v));
            }
            embeddings[name] = arr;
        }
        j["embeddings"] = std::move(embeddings);

        std::ofstream file(cachePath);
        if (!file.is_open()) {
            logger_->warn("[IntentCache] Could not open cache file for writing: " + cachePath);
            return false;
        }
        file << j.dump(2);
        logger_->info("[IntentCache] Cache saved to " + cachePath +
                      " (" + std::to_string(intentEmbeddings_.size()) + " intents)");
        return true;
    } catch (const std::exception& e) {
        logger_->error("[IntentCache] Failed to save cache: " + std::string(e.what()));
        return false;
    }
}

void LLMMessageHandler::loadIntentExamples() {
    if (!embeddingClient_) {
        logger_->warn("EmbeddingClient not available, intent classification disabled");
        loadDefaultIntents();
        return;
    }

    // 1. Пробуем загрузить из кэша
    if (!rebuildIntentCache_) {
        if (loadCacheFromFile()) {
            logger_->info("[IntentCache] Using cached intent embeddings");
            return;
        }
    } else {
        logger_->info("[IntentCache] Rebuild flag set, skipping cache");
    }

    // 2. Проверяем хэш intents.json
    std::string intentsPath = "../config/intents.json";
    std::ifstream intentsFile(intentsPath);
    if (!intentsFile.is_open()) {
        logger_->error("Could not open intents config: " + intentsPath +
                       ", loading default intents");
        loadDefaultIntents();
        return;
    }

    std::stringstream buf;
    buf << intentsFile.rdbuf();
    std::string intentsContent = buf.str();
    std::string currentHash = computeSha256(intentsContent);

    // 3. Сравниваем с кэшем
    if (!rebuildIntentCache_) {
        std::string cachePath = "../cache/intent_embeddings.json";
        std::ifstream cacheFile(cachePath);
        if (cacheFile.is_open()) {
            try {
                using json = nlohmann::json;
                json j;
                cacheFile >> j;
                std::string cachedHash = j.value("config_hash", "");

                if (cachedHash == currentHash) {
                    logger_->info("[IntentCache] Hash match (" + currentHash.substr(0, 16) +
                                  "), using cached embeddings");
                    loadCacheFromFile();
                    return;
                } else {
                    logger_->info("[IntentCache] Hash mismatch: cache=" + cachedHash.substr(0, 16) +
                                  " vs current=" + currentHash.substr(0, 16) +
                                  ", rebuilding");
                }
            } catch (const std::exception& e) {
                logger_->warn("[IntentCache] Failed to read cache hash: " +
                              std::string(e.what()) + ", rebuilding");
            }
        }
    }

    // 4. Перестраиваем кэш
    logger_->info("[IntentCache] Building new intent embeddings from config...");
    intentEmbeddings_.clear();

    using json = nlohmann::json;
    json j = json::parse(intentsContent);

    for (auto& [intentName, examples] : j.items()) {
        std::vector<std::vector<float>> exampleEmbeddings;
        for (auto& example : examples) {
            std::string text = example.get<std::string>();
            auto emb = embeddingClient_->embed(text);
            if (!emb.empty()) {
                exampleEmbeddings.push_back(std::move(emb));
            }
        }

        if (exampleEmbeddings.empty()) {
            logger_->warn("No embeddings computed for intent: " + intentName);
            continue;
        }

        // Вычисляем усреднённый эмбеддинг
        size_t dim = exampleEmbeddings[0].size();
        std::vector<float> averaged(dim, 0.0f);
        for (auto& e : exampleEmbeddings) {
            for (size_t i = 0; i < dim; ++i) {
                averaged[i] += e[i];
            }
        }
        for (size_t i = 0; i < dim; ++i) {
            averaged[i] /= exampleEmbeddings.size();
        }

        intentEmbeddings_[intentName] = std::move(averaged);
        logger_->info("[IntentCache] Computed embedding for: " + intentName +
                      " (" + std::to_string(exampleEmbeddings.size()) + " examples, dim=" +
                      std::to_string(dim) + ")");
    }

    // Сохраняем в кэш
    if (!intentEmbeddings_.empty()) {
        saveCacheToFile();
    } else {
        logger_->error("[IntentCache] No embeddings computed, intent classification unavailable");
    }
}

// Загружает захардкоженный дефолтный набор интенций (без эмбеддингов, только для фоллбэка)
void LLMMessageHandler::loadDefaultIntents() {
    // Дефолтные ключи — если embeddingClient_ недоступен, classifyIntent вернёт ""
    // Если embeddingClient_ доступен, но файл не найден, можно попробовать загрузить заново
    if (!embeddingClient_) return;

    static const std::unordered_map<std::string, std::vector<std::string>> defaultIntents = {
        {"жалоба",    {"надоело", "устал", "бесит", "плохо", "грустно"}},
        {"поиск совета", {"что делать", "как быть", "посоветуй", "помоги"}},
        {"проверка знаний", {"ты знаешь", "объясни", "почему", "как работает"}},
        {"рутина",    {"привет", "пока", "спасибо", "как дела", "ок"}}
    };

    for (auto& [intentName, examples] : defaultIntents) {
        std::vector<std::vector<float>> exampleEmbeddings;
        for (auto& example : examples) {
            auto emb = embeddingClient_->embed(example);
            if (!emb.empty()) {
                exampleEmbeddings.push_back(std::move(emb));
            }
        }

        if (exampleEmbeddings.empty()) continue;

        size_t dim = exampleEmbeddings[0].size();
        std::vector<float> averaged(dim, 0.0f);
        for (auto& e : exampleEmbeddings) {
            for (size_t i = 0; i < dim; ++i) {
                averaged[i] += e[i];
            }
        }
        for (size_t i = 0; i < dim; ++i) {
            averaged[i] /= exampleEmbeddings.size();
        }

        intentEmbeddings_[intentName] = std::move(averaged);
        logger_->info("Loaded DEFAULT intent embedding for: " + intentName);
    }
}

double LLMMessageHandler::cosineSimilarity(const std::vector<float>& a,
                                            const std::vector<float>& b) {
    if (a.size() != b.size() || a.empty()) return 0.0;

    double dot = 0.0, normA = 0.0, normB = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += static_cast<double>(a[i]) * b[i];
        normA += static_cast<double>(a[i]) * a[i];
        normB += static_cast<double>(b[i]) * b[i];
    }

    if (normA == 0.0 || normB == 0.0) return 0.0;
    return dot / (std::sqrt(normA) * std::sqrt(normB));
}

std::string LLMMessageHandler::classifyIntent(const std::string& text) {
    if (!embeddingClient_) {
        logger_->warn("EmbeddingClient is null, intent classification skipped");
        return "";
    }

    // Ленивая загрузка: если эмбеддинги ещё не загружены, пробуем загрузить
    if (intentEmbeddings_.empty()) {
        loadIntentExamples();
        if (intentEmbeddings_.empty()) return "";
    }

    auto queryEmb = embeddingClient_->embed(text);
    if (queryEmb.empty()) return "";

    std::string bestIntent;
    double bestScore = 0.0;

    for (auto& [name, emb] : intentEmbeddings_) {
        double sim = cosineSimilarity(queryEmb, emb);
        if (sim > bestScore) {
            bestScore = sim;
            bestIntent = name;
        }
    }

    logger_->debug("Intent: " + bestIntent + " (score: " + std::to_string(bestScore) + ")");

    if (bestScore >= intentThreshold_) {
        return bestIntent;
    }

    return "";
}

// ======================== Эвристика: сарказм ========================

bool LLMMessageHandler::detectSarcasm(const std::string& text) {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    int matchCount = 0;

    // 1. Кавычки вокруг слов (русские «» и английские "")
    bool hasRussianQuotes = (text.find("«") != std::string::npos && text.find("»") != std::string::npos);
    bool hasEnglishQuotes = (text.find("\"") != std::string::npos);
    if (hasRussianQuotes || hasEnglishQuotes) matchCount++;

    // 2. Слова-маркеры: "ага", "конечно", "ну-ну", "как же"
    static const char* sarcasm_markers[] = {
        "ага", "конечно", "ну-ну", "как же"
    };
    for (auto* m : sarcasm_markers) {
        if (lower.find(m) != std::string::npos) {
            matchCount++;
            break;  // считаем как один паттерн
        }
    }

    // 3. Восклицательный знак после потенциально ироничной фразы
    {
        size_t last = text.find_last_not_of(" 	\n\r");
        if (last != std::string::npos && text[last] == '!') {
            // Проверяем, что после последнего знака препинания (кроме !) есть слово
            size_t prev = text.find_last_of("!?.", last > 0 ? last - 1 : 0);
            if (prev == std::string::npos || (last - prev) > 10) {
                matchCount++;
            }
        }
    }

    // 4. Противопоставление: положительная лексика + "но"/"однако"
    static const char* positive_words[] = {
        "здорово", "классно", "отлично", "прекрасно", "замечательно",
        "блестяще", "восхитительно", "круто", "супер", "превосходно"
    };
    bool hasPositive = false;
    for (auto* w : positive_words) {
        if (lower.find(w) != std::string::npos) {
            hasPositive = true;
            break;
        }
    }
    bool hasContrast = (lower.find("но") != std::string::npos ||
                        lower.find("однако") != std::string::npos);
    if (hasPositive && hasContrast) matchCount++;

    return matchCount >= 2;
}

// ======================== Эвристика: когнитивная нагрузка ========================

double LLMMessageHandler::estimateCognitiveLoad(const std::string& text) {
    size_t len = text.length();
    size_t sentences = 0;
    for (char c : text) {
        if (c == '.' || c == '!' || c == '?') sentences++;
    }

    double load = (static_cast<double>(len) / 300.0) + (static_cast<double>(sentences) / 10.0);
    load = std::min(1.0, load);

    logger_->debug("Cognitive load: " + std::to_string(load));
    return load;
}


// ======================== Обновление полей диалога на основе ответа ========================

float LLMMessageHandler::estimateSelfConfidence(const std::string& text) const {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    double score = 0.7; // базовое значение

    // Неуверенность снижает
    static const char* unsure_words[] = {
        "возможно", "наверное", "может быть", "я думаю", "похоже", "вероятно",
        "кажется", "предположительно", "скорее всего", "видимо", "пожалуй"
    };
    int unsureCount = 0;
    for (auto* w : unsure_words) {
        if (lower.find(w) != std::string::npos) unsureCount++;
    }
    score -= unsureCount * 0.08;

    // Уверенность повышает
    static const char* sure_words[] = {
        "точно", "безусловно", "несомненно", "очевидно", "точно знаю",
        "мне известно", "я знаю", "гарантирую", "подтверждаю"
    };
    int sureCount = 0;
    for (auto* w : sure_words) {
        if (lower.find(w) != std::string::npos) sureCount++;
    }
    score += sureCount * 0.07;

    return static_cast<float>(std::max(0.0, std::min(1.0, score)));
}

float LLMMessageHandler::estimateDialogueTemperature(const std::string& text, float currentTemp) const {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    double emotionScore = 0.0;

    // Положительные слова
    static const char* positive_words[] = {
        "отлично", "замечательно", "рада", "здорово", "прекрасно", "восхитительно",
        "супер", "классно", "радость", "приятно", "хорошо", "благодарю",
        "спасибо", "люблю", "люблю", "счастье", "восторг", "ура"
    };
    int posCount = 0;
    for (auto* w : positive_words) {
        if (lower.find(w) != std::string::npos) posCount++;
    }
    emotionScore += posCount * 0.15;

    // Отрицательные слова
    static const char* negative_words[] = {
        "жаль", "плохо", "грустно", "раздражает", "печально", "горько",
        "обидно", "тяжело", "усталость", "беда", "проблема", "больно",
        "страшно", "тревожно", "разочарование", "тоска"
    };
    int negCount = 0;
    for (auto* w : negative_words) {
        if (lower.find(w) != std::string::npos) negCount++;
    }
    emotionScore -= negCount * 0.15;

    // Нормализация [-1, 1]
    emotionScore = std::max(-1.0, std::min(1.0, emotionScore));

    // Формула сглаживания: new = old * 0.6 + new * 0.4
    float newTemp = currentTemp * 0.6f + static_cast<float>(emotionScore) * 0.4f;
    newTemp = std::max(-1.0f, std::min(1.0f, newTemp));

    logger_->debug("[DialogFields] dialogue temp: old=" + std::to_string(currentTemp) +
                   " emotion=" + std::to_string(emotionScore) + " new=" + std::to_string(newTemp));
    return newTemp;
}

std::string LLMMessageHandler::estimatePendingCommunicativeAct(const std::string& text) const {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    // Вопросительный знак в конце → ожидаю ответа
    size_t lastChar = text.find_last_not_of(" 	\n\r");
    if (lastChar != std::string::npos && text[lastChar] == '?') {
        return "ожидаю_ответа";
    }

    // Фразы возврата к теме
    static const char* return_phrases[] = {
        "вернёмся к этому позже", "расскажу в другой раз", "позже обсудим",
        "отложим это", "вернёмся к этому"
    };
    for (auto* p : return_phrases) {
        if (lower.find(p) != std::string::npos) return "возврат_к_теме";
    }

    // Призыв к действию
    static const char* action_phrases[] = {
        "напиши", "пришли", "позвони", "сообщи", "напиши мне", "позвони мне",
        "дай знать", "напомни", "скажи когда"
    };
    for (auto* p : action_phrases) {
        if (lower.find(p) != std::string::npos) return "запрос_действия";
    }

    // Завершение темы
    static const char* closing_phrases[] = {
        "итак", "в общем", "резюмируя", "подводя итог", "таким образом"
    };
    for (auto* p : closing_phrases) {
        if (lower.find(p) != std::string::npos) return "завершение";
    }

    // По умолчанию — продолжение
    return "продолжение";
}

float LLMMessageHandler::estimateMirrorDegree(const std::string& userText,
                                               const std::string& responseText) const {
    // 1. Сравнение длины
    float lenUser = static_cast<float>(userText.size());
    float lenResponse = static_cast<float>(responseText.size());
    float maxLen = std::max(lenUser, lenResponse);
    float lenSim = maxLen > 0 ? 1.0f - std::abs(lenResponse - lenUser) / maxLen : 0.5f;

    // 2. Уровень формальности (доля слов > 7 букв как индикатор сложных слов)
    auto countLongWords = [](const std::string& text) -> int {
        int count = 0;
        int total = 0;
        std::istringstream iss(text);
        std::string word;
        while (iss >> word) {
            total++;
            // Убираем пунктуацию
            size_t start = word.find_first_of("abcdefghijklmnopqrstuvwxyzа-яА-ЯёЁ");
            size_t end = word.find_last_of("abcdefghijklmnopqrstuvwxyzа-яА-ЯёЁ");
            if (start != std::string::npos && end - start > 7) {
                count++;
            }
        }
        return total > 0 ? count : 0;
    };

    int longUser = countLongWords(userText);
    int longResponse = countLongWords(responseText);
    int totalUser = 0, totalResponse = 0;
    {
        std::istringstream iss1(userText), iss2(responseText);
        std::string w;
        while (iss1 >> w) totalUser++;
        while (iss2 >> w) totalResponse++;
    }

    float formalityUser = totalUser > 0 ? static_cast<float>(longUser) / totalUser : 0.0f;
    float formalityResponse = totalResponse > 0 ? static_cast<float>(longResponse) / totalResponse : 0.0f;
    float formSim = 1.0f - std::abs(static_cast<double>(formalityUser - formalityResponse));

    // 3. Сравниваем эмодзи и восклицательные знаки
    auto countExclam = [](const std::string& text) -> int {
        int c = 0;
        for (char ch : text) if (ch == '!') c++;
        return c;
    };
    int exclUser = countExclam(userText);
    int exclResp = countExclam(responseText);
    float exclSim = std::max(exclUser, exclResp) > 0
        ? 1.0f - std::abs(exclResp - exclUser) / std::max(exclUser, exclResp)
        : 0.8f; // если ни у кого нет восклицательных — считаем нейтрально похожими

    // Среднее арифметическое
    float mirror = (lenSim + static_cast<float>(formSim) + exclSim) / 3.0f;
    return std::max(0.0f, std::min(1.0f, mirror));
}

std::vector<std::string> LLMMessageHandler::extractSignificantWords(const std::string& text) const {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    // Служебные слова для исключения
    static const std::unordered_set<std::string> stopWords = {
        "и", "в", "не", "на", "с", "по", "к", "у", "о", "из", "от", "для",
        "что", "это", "как", "так", "все", "ещё", "уже", "тоже", "сейчас",
        "только", "мне", "тебе", "нам", "их", "он", "она", "оно", "они",
        "я", "ты", "мы", "вы", "а", "но", "или", "если", "потом", "потому",
        "потому_что", "ведь", "же", "ли", "бы", "да", "нет", "вот",
        "это", "такой", "такая", "такое", "такие", "тот", "та", "то", "те"
    };

    std::unordered_set<std::string> uniqueWords;
    std::istringstream iss(text);
    std::string word;
    while (iss >> word) {
        // Убираем пунктуацию
        size_t start = word.find_first_of("abcdefghijklmnopqrstuvwxyzа-яА-ЯёЁ");
        size_t end = word.find_last_of("abcdefghijklmnopqrstuvwxyzа-яА-ЯёЁ");
        if (start == std::string::npos) continue;

        std::string clean = word.substr(start, end - start + 1);
        std::string cleanLower;
        std::transform(clean.begin(), clean.end(), std::back_inserter(cleanLower),
                       [](unsigned char c) { return std::tolower(c); });

        if (cleanLower.size() < 3) continue; // короткие слова исключаем
        if (stopWords.count(cleanLower) > 0) continue;

        uniqueWords.insert(cleanLower);
    }

    // Берём 2 уникальных слова (порядок не важен, главное — уникальность)
    std::vector<std::string> result;
    int i = 0;
    for (const auto& w : uniqueWords) {
        if (i++ >= 2) break;
        result.push_back(w);
    }

    return result;
}

void LLMMessageHandler::updateCommitmentsOnReply(std::vector<std::string>& promises,
                                                  bool& pending,
                                                  const std::string& responseText) const {
    std::string lower = responseText;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    // Фразы откладывания
    bool delaying = false;
    static const char* delay_phrases[] = {
        "расскажу позже", "позже расскажу", "вернусь к этому", "позже отвечу",
        "позже обсудим", "потом расскажу", "напишу потом"
    };
    for (auto* p : delay_phrases) {
        if (lower.find(p) != std::string::npos) {
            delaying = true;
            break;
        }
    }

    // Если есть откладывание — оставляем как есть
    if (delaying) return;

    // Иначе удаляем все обещания (считаем выполненными или неактуальными)
    promises.clear();
    pending = false;
}


std::string LLMMessageHandler::buildSystemPrompt(const WorkingMemoryState& mem) const {
    std::string result = systemPrompt_;

    if (selfModel_ && selfModel_->hasState()) {
        result += "\n\nМоё текущее состояние/настроение:\n";
        result += selfModel_->getDescription();

        const auto& interests = selfModel_->getInterests();
        if (!interests.empty()) {
            result += "\nМои интересы: ";
            for (size_t i = 0; i < interests.size(); ++i) {
                if (i > 0) result += ", ";
                result += interests[i];
            }
        }

        const auto& goals = selfModel_->getGoals();
        if (!goals.empty()) {
            result += "\nМои цели: ";
            for (size_t i = 0; i < goals.size(); ++i) {
                if (i > 0) result += ", ";
                result += goals[i];
            }
        }
    }

    // ===== Динамические инструкции из рабочей памяти =====
    std::string memoryInstructions = workingMemory_->compile_memory_to_instructions(mem);
    if (!memoryInstructions.empty()) {
        result += "\n\n=== РАБОЧАЯ ПАМЯТЬ ===\n\n" + memoryInstructions;
        if (userOutput_) {
            userOutput_->onSystemPrompt("\n\n=== РАБОЧАЯ ПАМЯТЬ ===\n\n" + memoryInstructions);
        }
    }

    // Инструкция блока состояния — в самом конце, чтобы модель точно её увидела
    result += "\n\n=== ОБЯЗАТЕЛЬНО ===\n"
              "Перед ответом напиши блок <state> с JSON  и ОБЯЗАТЕЛЬНО закрой его </state>, вот шаблон: "
              "<state>{\"current_topic\":\"краткая тема\",\"episodic_glimpse\":\"образ пользователя\","
              "\"pending_promises\":[],\"pending\":false,"
              "\"draft_emotional_color\":\"одно из: тепло/ирония/сочувствие/нейтрально/поддержка/юмор\"}</state>\n"
              "После </state> напиши --- и затем свой ответ. Этот блок не виден пользователю.";

    // Логирование
    logger_->debug("Compiled memory instructions (" + std::to_string(memoryInstructions.size()) +
                   " chars): " + memoryInstructions);
    logger_->debug("Full system prompt (" + std::to_string(result.size()) + " chars)");

    return result;
}

} // namespace core
