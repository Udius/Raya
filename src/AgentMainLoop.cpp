// src/AgentMainLoop.cpp
#include "core/AgentMainLoop.h"

#include "common/ILogger.h"

#include <fstream>
#include <filesystem>
#include <sstream>
#include <algorithm>
#include <chrono>
#include <thread>
#include <future>
#include <regex>
#include <mutex>

// Простая реализация JSON-парсинга без внешних зависимостей
// Используем nlohmann/json, который уже есть в проекте
#include <nlohmann/json.hpp>

namespace core {

// ===== Реализация работы с temp.json =====

AgentMainLoop::TempData AgentMainLoop::loadTempData() {
    TempData data;
    
    std::ifstream file(tempPath_);
    if (!file.is_open()) {
        logger_->debug("Temp file not found, starting fresh: " + tempPath_);
        return data;
    }
    
    try {
        using json = nlohmann::json;
        json j;
        file >> j;
        
        if (j.contains("openChats")) {
            for (auto& id : j["openChats"]) {
                data.openChats.push_back(id.get<int64_t>());
            }
        }
        
        if (j.contains("sessions")) {
            for (auto& [chatIdStr, session] : j["sessions"].items()) {
                int64_t chatId = std::stoll(chatIdStr);
                ChatSession s;
                if (session.contains("messageIds")) {
                    for (auto& mid : session["messageIds"]) {
                        s.messageIds.push_back(mid.get<int64_t>());
                    }
                }
                data.sessions[chatId] = std::move(s);
            }
        }
    } catch (const std::exception& e) {
        logger_->error("Failed to load temp data: " + std::string(e.what()));
    }
    
    return data;
}

void AgentMainLoop::saveTempData(const TempData& data) {
    // Создаём директорию, если не существует
    std::filesystem::path path(tempPath_);
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path());
    }
    
    using json = nlohmann::json;
    json j;
    
    json openChats = json::array();
    for (auto id : data.openChats) {
        openChats.push_back(id);
    }
    j["openChats"] = openChats;
    
    json sessions = json::object();
    for (auto& [chatId, session] : data.sessions) {
        json msgIds = json::array();
        for (auto mid : session.messageIds) {
            msgIds.push_back(mid);
        }
        sessions[std::to_string(chatId)] = {{"messageIds", msgIds}};
    }
    j["sessions"] = sessions;
    
    std::ofstream file(tempPath_);
    if (file.is_open()) {
        file << j.dump(2);
        file.close();
    } else {
        logger_->error("Failed to save temp data: " + tempPath_);
    }
}

void AgentMainLoop::checkAndCleanTempAtStartup() {
    TempData data = loadTempData();
    
    if (!data.openChats.empty() || !data.sessions.empty()) {
        logger_->error("Found incomplete session data at startup. Cleaning temp file.");
        logger_->error("Open chats: " + std::to_string(data.openChats.size()) + 
                      ", Sessions: " + std::to_string(data.sessions.size()));
        
        // Очищаем temp
        TempData clean;
        saveTempData(clean);
    }
}

// ===== Реализация приоритизации чатов =====

bool AgentMainLoop::isPapikChat(int64_t chatId) const {
    return chatId == papikChatId_;
}

bool AgentMainLoop::isChatAllowed(int64_t chatId) const {
    if (accessMode_ == "papik_only") {
        return isPapikChat(chatId);
    } else if (accessMode_ == "pinned_only") {
        return isPapikChat(chatId) || client_->isChatPinned(chatId);
    } else {
        return true;
    }
}

int64_t AgentMainLoop::selectHighestPriorityChat(
    const std::vector<telegram::ChatInfo>& unreadChats) {
    
    if (unreadChats.empty()) {
        return 0;
    }
    
    // Приоритет 1: чат папика
    for (const auto& chat : unreadChats) {
        if (isPapikChat(chat.id)) {
            logger_->debug("Selected papik chat: " + std::to_string(chat.id));
            return chat.id;
        }
    }
    
    // Приоритет 2: закреплённый чат (с unread_count > 0)
    for (const auto& chat : unreadChats) {
        if (client_->isChatPinned(chat.id) && isChatAllowed(chat.id)) {
            logger_->debug("Selected pinned chat: " + std::to_string(chat.id));
            return chat.id;
        }
    }
    
    // Приоритет 3: самый старый чат (первый в списке — TDLib возвращает по убыванию приоритета)
    if (isChatAllowed(unreadChats[0].id)) {
        logger_->debug("Selected oldest chat: " + std::to_string(unreadChats[0].id));
        return unreadChats[0].id;
    }
    return 0;
}

// ===== Основной цикл =====

AgentMainLoop::AgentMainLoop(
    std::shared_ptr<telegram::ITelegramClient> client,
    std::shared_ptr<IMessageHandler> handler,
    int64_t papikChatId,
    std::shared_ptr<common::ILogger> logger,
    std::shared_ptr<common::UserOutput> userOutput,
    const std::string& tempPath,
    const std::string& accessMode)
    : client_(std::move(client))
    , handler_(std::move(handler))
    , papikChatId_(papikChatId)
    , logger_(logger ? logger : std::make_shared<common::NullLogger>())
    , userOutput_(std::move(userOutput))
    , tempPath_(tempPath)
    , accessMode_(accessMode) {
    
    // Создаём директорию для temp файла, если не существует
    std::filesystem::path path(tempPath_);
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path());
    }
}

AgentMainLoop::~AgentMainLoop() {
    stop();
}

void AgentMainLoop::run() {
    if (running_.exchange(true)) {
        logger_->warn("AgentMainLoop::run() called while already running");
        return;
    }
    
    shouldStop_ = false;
    logger_->info("AgentMainLoop started");
    
    // Шаг 1: Проверяем temp при запуске
    checkAndCleanTempAtStartup();
    
    // Запускаем основной цикл
    mainLoop();
    
    logger_->info("AgentMainLoop stopped");
    running_ = false;
}

void AgentMainLoop::stop() {
    if (!running_.load()) {
        logger_->warn("stop() called on stopped loop");
        return;
    }
    logger_->info("Stopping AgentMainLoop...");
    shouldStop_ = true;
}

void AgentMainLoop::mainLoop() {
    while (!shouldStop_.load()) {
        try {
            std::this_thread::sleep_for(std::chrono::milliseconds(1000));

            // Шаг 2: Получаем список чатов с непрочитанными сообщениями
            auto chats = client_->getChats(50, 0).get();
            
            // Фильтруем только чаты с непрочитанными сообщениями
            std::vector<telegram::ChatInfo> unreadChats;
            for (const auto& chat : chats) {
                if (chat.unread_count > 0) {
                    unreadChats.push_back(chat);
                }
            }
            
            if (unreadChats.empty()) {
                // Нет непрочитанных чатов
                continue;
            }
            
            // Шаг 3: Выбираем самый приоритетный чат
            int64_t selectedChatId = selectHighestPriorityChat(unreadChats);
            if (selectedChatId == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }
            
            // Проверяем доступ
            if (!isChatAllowed(selectedChatId)) {
                logger_->warn("[MainLoop] Chat " + std::to_string(selectedChatId) + 
                              " ignored (access mode: " + accessMode_ + ")");
                continue;
            }
            
            // Шаг 3 (продолжение): Открываем чат
            try {
                client_->openChat(selectedChatId).get();
                logger_->info("Opened chat: " + std::to_string(selectedChatId));
            } catch (const std::exception& e) {
                logger_->error("Failed to open chat " + std::to_string(selectedChatId) + 
                              ": " + std::string(e.what()));
                continue;
            }
            
            // Шаг 4-10: Обрабатываем чат
            processChat(selectedChatId);
            
        } catch (const std::exception& e) {
            logger_->error("Error in main loop: " + std::string(e.what()));
        }
    }
}

// ===== Обработка одного чата =====

void AgentMainLoop::processChat(int64_t chatId) {
    bool hasInsertMessages = false;
    
    // Очередь создаётся ОДИН РАЗ до входа в цикл (теперь shared_ptr)
    auto queue = std::make_shared<MessageQueue>(chatId, client_, logger_);
    queue->startAsync();  // поток запускается и ждёт сообщений
    
    do {
        // Шаг 4: Собираем непрочитанные сообщения
        auto messages = collectUnreadMessages(chatId);
        
        if (messages.empty()) {
            logger_->debug("No unread messages in chat " + std::to_string(chatId));
            break;
        }
        
        // Извлекаем тексты и ID сообщений
        std::vector<std::string> texts;
        std::vector<int64_t> messageIds;
        for (const auto& msg : messages) {
            texts.push_back(msg.text);
            messageIds.push_back(msg.id);
        }

        logger_->info("Collected " + std::to_string(texts.size()) + 
                      " messages from chat " + std::to_string(chatId));
        
        // Сохраняем сессию в temp
        TempData data = loadTempData();
        data.openChats.push_back(chatId);
        data.sessions[chatId] = {messageIds};
        saveTempData(data);
        
        // Шаг 5: Запускаем LLM асинхронно (не блокируем процесс)
        std::future<std::string> responseFuture;
        try {
            responseFuture = handler_->handleBatchAsync(chatId, texts, messageIds);
            logger_->debug("LLM processing started asynchronously for chat " + std::to_string(chatId));
        } catch (const std::exception& e) {
            logger_->error("Failed to start LLM processing for chat " + std::to_string(chatId) + 
                          ": " + std::string(e.what()));
            break;
        }
        
        // Шаг 6: Помечаем сообщения как прочитанные (не ждём LLM)
        markMessagesRead(chatId, messageIds);
        
        // Шаг 7: Отправляем действие "печатает" (не ждём LLM)
        sendTypingAction(chatId);
        
        // Шаг 8: Ожидаем ответ от ЛЛМ (блокируемся)
        std::string response;
        try {
            response = responseFuture.get();
            logger_->info("LLM response received for chat " + std::to_string(chatId) + 
                         " (length: " + std::to_string(response.size()) + ")");
        } catch (const std::exception& e) {
            logger_->error("LLM handler failed for chat " + std::to_string(chatId) + 
                          ": " + std::string(e.what()));
            break;
        }
        
        if (response.empty()) {
            logger_->debug("Empty response from LLM for chat " + std::to_string(chatId));
            break;
        }
        
        // Шаг 9: Разбиваем ответ и добавляем в очередь
        auto splitParts = splitResponse(response);
        if (!splitParts.empty()) {
            std::vector<MessageQueue::QueuedMessage> queuedMessages;
            for (const auto& [text, delay] : splitParts) {
                if (!text.empty()) {
                    queuedMessages.push_back({text, delay});
                }
            }
            if (!queuedMessages.empty()) {
                queue->addMessages(queuedMessages);
            }
        }
        
        // Очищаем сессию из temp (сообщения уже в очереди)
        TempData dataAfter = loadTempData();
        if (dataAfter.sessions.count(chatId)) {
            dataAfter.sessions[chatId].messageIds.clear();
            saveTempData(dataAfter);
        }
        /*
        // Шаг 10: Проверяем "втиснувшиеся" сообщения
        auto newMessages = collectUnreadMessages(chatId);
        
        if (!newMessages.empty()) {
            logger_->info("Found " + std::to_string(newMessages.size()) + 
                         " insert messages in chat " + std::to_string(chatId));
            
            // Добавляем втиснувшиеся с задержкой 6 секунд
            std::vector<MessageQueue::QueuedMessage> insertMessages;
            for (const auto& msg : newMessages) {
                insertMessages.push_back({msg.text, 6.0});
            }
            queue->addMessages(insertMessages);
            hasInsertMessages = true;
        } else {
            hasInsertMessages = false;
        }
        */
    } while (hasInsertMessages && !shouldStop_.load());
    
    // Выходим из чата: останавливаем очередь и ждём завершения отправки
    logger_->info("processChat: stopping message queue for chat " + std::to_string(chatId));
    queue->stop();                // устанавливаем флаг остановки
    queue->waitForCompletion();   // дожидаемся завершения потока (join)
    
    // Закрываем чат
    try {
        client_->closeChat(chatId).get();
        logger_->info("Closed chat: " + std::to_string(chatId));
    } catch (const std::exception& e) {
        logger_->error("Failed to close chat: " + std::string(e.what()));
    }
}

// ===== Методы обработки чата =====

std::vector<telegram::ITelegramClient::ChatMessage> 
AgentMainLoop::collectUnreadMessages(int64_t chatId) {
    try {
        // Используем getUnreadMessages — возвращает только непрочитанные сообщения
        auto messages = client_->getUnreadMessages(chatId, 50).get();
        logger_->debug("Collected " + std::to_string(messages.size()) + 
                      " unread messages from chat " + std::to_string(chatId));
        return messages;
    } catch (const std::exception& e) {
        logger_->error("Failed to collect messages from chat " + std::to_string(chatId) + 
                      ": " + std::string(e.what()));
        return {};
    }
}

void AgentMainLoop::markMessagesRead(int64_t chatId, const std::vector<int64_t>& messageIds) {
    if (messageIds.empty()) return;
    
    try {
        client_->viewMessages(chatId, messageIds, true).get();
        logger_->debug("Marked " + std::to_string(messageIds.size()) + 
                      " messages as read in chat " + std::to_string(chatId));
    } catch (const std::exception& e) {
        logger_->error("Failed to mark messages as read: " + std::string(e.what()));
    }
}

void AgentMainLoop::sendTypingAction(int64_t chatId) {
    try {
        client_->sendChatAction(chatId, "typing").get();
        logger_->debug("Sent typing action to chat " + std::to_string(chatId));
    } catch (const std::exception& e) {
        logger_->error("Failed to send typing action: " + std::string(e.what()));
    }
}

std::vector<std::pair<std::string, double>> AgentMainLoop::splitResponse(const std::string& fullResponse) {
    // Паттерн: nextMessage(time) — регистр не важен, time необязателен
    // Если time отсутствует — дефолтная задержка 1.0 сек
    static const std::regex pattern(
        R"(\s*next\s*message\s*\(\s*(\d*\.?\d*)?\s*\)\s*)",
        std::regex_constants::icase
    );
    
    const double defaultDelay = 1.0;
    const double minDelay = 1.0;
    const double maxDelay = 6.0;
    
    std::vector<std::pair<std::string, double>> result;
    
    // Ищем все вхождения паттерна
    auto begin = std::sregex_iterator(fullResponse.begin(), fullResponse.end(), pattern);
    auto end = std::sregex_iterator();
    
    if (begin == end) {
        // Тег не найден — возвращаем всё как одно сообщение
        logger_->debug("splitResponse: no nextMessage tags found, returning as single message");
        result.push_back({fullResponse, 0.0});
        return result;
    }
    
    // Разбиваем текст по тегам
    size_t pos = 0;
    for (auto it = begin; it != end; ++it) {
        const auto& match = it->str();
        size_t matchPos = it->position();
        
        // Текст до тега
        std::string text = fullResponse.substr(pos, matchPos - pos);
        
        // Убираем \n и пробелы по краям
        // trim left
        size_t start = text.find_first_not_of(" \n\r	");
        if (start != std::string::npos) {
            text = text.substr(start);
        } else {
            text = "";
        }
        // trim right
        if (!text.empty()) {
            size_t end = text.find_last_not_of(" \n\r	");
            text = text.substr(0, end + 1);
        }
        
        // Извлекаем задержку
        double delay = defaultDelay;
        if (!it->prefix().str().empty()) {
            // Есть число в скобках
            std::string numStr = (*it)[1].str();
            if (!numStr.empty()) {
                try {
                    delay = std::stod(numStr);
                } catch (...) {
                    delay = defaultDelay;
                }
            }
        }
        
        // Ограничиваем задержку
        if (delay < minDelay) delay = minDelay;
        if (delay > maxDelay) delay = maxDelay;
        
        if (!text.empty()) {
            result.push_back({text, delay});
        }
        
        pos = matchPos + match.size();
    }
    
    // Остаток после последнего тега
    std::string text = fullResponse.substr(pos);
    // trim
    size_t start = text.find_first_not_of(" \n\r	");
    if (start != std::string::npos) {
        text = text.substr(start);
    } else {
        text = "";
    }
    if (!text.empty()) {
        size_t end = text.find_last_not_of(" \n\r	");
        text = text.substr(0, end + 1);
    }
    
    if (!text.empty()) {
        result.push_back({text, defaultDelay});
    }
    
    logger_->debug("splitResponse: split into " + std::to_string(result.size()) + " messages");
    
    return result;
}

void AgentMainLoop::sendReply(int64_t chatId, const std::vector<std::string>& responses) {
    for (const auto& response : responses) {
        if (response.empty()) continue;
        
        try {
            auto result = client_->sendMessage(chatId, response).get();
            logger_->info("Sent reply to chat " + std::to_string(chatId) + 
                         " (messageId: " + std::to_string(result.messageId) + ")");
        } catch (const std::exception& e) {
            logger_->error("Failed to send reply to chat " + std::to_string(chatId) + 
                          ": " + std::string(e.what()));
        }
    }
}

bool AgentMainLoop::processInsertMessages(int64_t chatId, int64_t fromChatId,
                                          const std::vector<int64_t>& newMessageIds) {
    if (newMessageIds.empty()) return false;
    
    logger_->info("Forwarding " + std::to_string(newMessageIds.size()) + 
                 " insert messages from chat " + std::to_string(fromChatId) +
                 " to chat " + std::to_string(chatId));
    
    try {
        // Пересылаем сообщения (forwardMessages)
        client_->forwardMessages(chatId, fromChatId, newMessageIds, false).get();
        logger_->info("Forwarded insert messages successfully");
    } catch (const std::exception& e) {
        logger_->error("Failed to forward insert messages: " + std::string(e.what()));
        return false;
    }
    
    return true;
}

// ===== MessageQueue реализация =====

MessageQueue::MessageQueue(int64_t chatId,
                           std::shared_ptr<telegram::ITelegramClient> client,
                           std::shared_ptr<common::ILogger> logger)
    : chatId_(chatId)
    , client_(std::move(client))
    , logger_(std::move(logger))
    , running_(false)
    , stopped_(false)
    , cancelled_(false)
    , complete_(false) {}

MessageQueue::~MessageQueue() {
    stop();
    if (workerThread_.joinable()) {
        workerThread_.join();
    }
}

void MessageQueue::startAsync() {
    if (running_.exchange(true)) {
        logger_->warn("MessageQueue already running for chat " + std::to_string(chatId_));
        return;
    }
    logger_->info("MessageQueue started for chat " + std::to_string(chatId_));
    workerThread_ = std::thread(&MessageQueue::worker, this);
}

void MessageQueue::addMessages(const std::vector<QueuedMessage>& messages) {
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        messages_.insert(messages_.end(), messages.begin(), messages.end());
    }
    cv_.notify_one();
    logger_->debug("MessageQueue: added " + std::to_string(messages.size()) +
                   " messages for chat " + std::to_string(chatId_) +
                   " (total in queue: " + std::to_string(messages_.size()) + ")");
}

void MessageQueue::stop() {
    if (!running_.load()) return;
    logger_->info("MessageQueue stopping for chat " + std::to_string(chatId_));
    stopped_.store(true);
    cv_.notify_all();
    // Не вызываем join() здесь – пусть waitForCompletion() сделает это.
}

void MessageQueue::waitForCompletion() {
    if (workerThread_.joinable()) {
        workerThread_.join();
    }
    running_.store(false);
    logger_->info("MessageQueue completed for chat " + std::to_string(chatId_));
}

void MessageQueue::cancel() {
    cancelled_.store(true);
    cv_.notify_all();
}

bool MessageQueue::isComplete() const {
    return complete_.load();
}

bool MessageQueue::isCancelled() const {
    return cancelled_.load();
}

void MessageQueue::worker() {
    try {
        while (!cancelled_.load()) {
            QueuedMessage msg;
            {
                std::unique_lock<std::mutex> lock(queueMutex_);
                cv_.wait(lock, [this] {
                    return !messages_.empty() || cancelled_.load() || stopped_.load();
                });

                if (cancelled_.load()) {
                    messages_.clear();
                    break;
                }

                // Если остановлены и очередь пуста – выходим
                if (stopped_.load() && messages_.empty()) {
                    break;
                }

                // Если очередь пуста (проснулись по другой причине) – продолжаем ждать
                if (messages_.empty()) {
                    continue;
                }

                msg = messages_.front();
                messages_.erase(messages_.begin());
            }

            // Отправляем действие "печатает" перед каждым сообщением
            try {
                client_->sendChatAction(chatId_, "typing").get();
            } catch (const std::exception& e) {
                logger_->warn("Failed to send typing action: " + std::string(e.what()));
            }

            // Отправляем сообщение
            if (!msg.text.empty()) {
                try {
                    client_->sendMessage(chatId_, msg.text).get();
                    logger_->debug("MessageQueue: sent message to chat " + std::to_string(chatId_));
                } catch (const std::exception& e) {
                    logger_->error("MessageQueue: failed to send message: " + std::string(e.what()));
                }
            }

            // Задержка перед следующим сообщением
            if (msg.delay > 0.0) {
                std::this_thread::sleep_for(
                    std::chrono::milliseconds(static_cast<int>(msg.delay * 1000))
                );
            }
        }

        complete_.store(true);
        running_.store(false);

        // Отменяем действие "печатает" при завершении
        try {
            client_->cancelChatAction(chatId_).get();
        } catch (...) {}

    } catch (const std::exception& e) {
        logger_->error("MessageQueue worker error: " + std::string(e.what()));
        complete_.store(true);
        running_.store(false);
    }
}

} // namespace core
