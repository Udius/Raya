// include/core/AgentMainLoop.h
#pragma once

#include "telegram/ITelegramClient.h"
#include "core/IMessageHandler.h"
#include "common/ILogger.h"
#include "common/UserOutput.h"

#include <memory>
#include <atomic>
#include <thread>
#include <string>
#include <vector>
#include <cstdint>

namespace core {

/**
 * @brief Асинхронная очередь отправки сообщений с задержками.
 * 
 * Отправляет сообщения с указанными задержками в отдельном потоке.
 * Каждый чат имеет свою очередь — нет блокировок между чатами.
 */
class MessageQueue {
public:
    struct QueuedMessage {
        std::string text;
        double delay;  // задержка в секундах перед отправкой (0 = сразу)
    };

    MessageQueue(int64_t chatId,
                 std::shared_ptr<telegram::ITelegramClient> client,
                 const std::vector<QueuedMessage>& messages,
                 std::shared_ptr<common::ILogger> logger);
    
    ~MessageQueue();

    /// Запустить очередь в отдельном потоке
    void startAsync();
    
    /// Отменить очередь и остановить отправку
    void cancel();
    
    /// Дождаться завершения или отмены
    void waitForCompletion();
    
    /// Проверить, завершена ли очередь
    [[nodiscard]] bool isComplete() const;
    
    /// Проверить, отменена ли очередь
    [[nodiscard]] bool isCancelled() const;

private:
    void worker();
    void sendTypingLoop();

    int64_t chatId_;
    std::shared_ptr<telegram::ITelegramClient> client_;
    std::vector<QueuedMessage> messages_;
    std::shared_ptr<common::ILogger> logger_;

    std::atomic<bool> running_{false};
    std::atomic<bool> cancelled_{false};
    std::atomic<bool> complete_{false};
    std::thread workerThread_;
    std::thread typingThread_;
};

/**
 * @brief Основной цикл агента Raya.
 * 
 * Новый подход к обработке сообщений:
 * 1. При запуске проверяет temp.json на наличие незавершённых сессий
 * 2. Выбирает чат по приоритету (папик > закреплённый > самый старый)
 * 3. Обрабатывает все непрочитанные сообщения в чате как пакет
 * 4. Отвечает, затем проверяет "втиснувшиеся" сообщения
 * 5. Переходит к следующему чату
 */
class AgentMainLoop {
public:
    /**
     * @param client   Telegram-клиент
     * @param handler  Обработчик сообщений (LLMMessageHandler)
     * @param papikChatId ID чата папика (высший приоритет)
     * @param logger   Логгер
     * @param userOutput Вывод для пользователя
     * @param tempPath Путь к файлу temp.json (по умолчанию build/tdata/temp.json)
     */
    AgentMainLoop(
        std::shared_ptr<telegram::ITelegramClient> client,
        std::shared_ptr<IMessageHandler> handler,
        int64_t papikChatId,
        std::shared_ptr<common::ILogger> logger = std::make_shared<common::NullLogger>(),
        std::shared_ptr<common::UserOutput> userOutput = nullptr,
        const std::string& tempPath = "build/tdata/temp.json"
    );
    
    ~AgentMainLoop();

    /// Запустить основной цикл (блокирующий).
    void run();

    /// Остановить цикл (неблокирующий).
    void stop();

    /// Проверить, работает ли цикл.
    [[nodiscard]] bool isRunning() const { return running_.load(); }

private:
    // ===== Структуры для temp.json =====
    
    struct ChatSession {
        std::vector<int64_t> messageIds;  // ID сообщений, на которые отвечаем
    };

    struct TempData {
        std::vector<int64_t> openChats;              // ID открытых чатов
        std::unordered_map<int64_t, ChatSession> sessions;  // чат -> сессия
    };

    // ===== Поля =====
    std::shared_ptr<telegram::ITelegramClient> client_;
    std::shared_ptr<IMessageHandler> handler_;
    std::shared_ptr<common::ILogger> logger_;
    std::shared_ptr<common::UserOutput> userOutput_;
    int64_t papikChatId_;
    std::string tempPath_;

    std::atomic<bool> running_{false};
    std::atomic<bool> shouldStop_{false};

    // ===== Методы работы с temp.json =====
    
    /// Загрузить данные из temp.json
    TempData loadTempData();
    
    /// Сохранить данные в temp.json
    void saveTempData(const TempData& data);
    
    /// Проверить и очистить незавершённые сессии при запуске
    void checkAndCleanTempAtStartup();
    
    // ===== Методы приоритизации чатов =====
    
    /// Выбрать самый приоритетный чат из непрочитанных
    int64_t selectHighestPriorityChat(const std::vector<telegram::ChatInfo>& unreadChats);
    
    /// Проверить, является ли чат чатом папика
    bool isPapikChat(int64_t chatId) const;
    
    // ===== Основной цикл =====
    
    /// Главная петля — выбор чатов и обработка
    void mainLoop();
    
    /// Обработка одного чата (цикл 4-10)
    void processChat(int64_t chatId);
    
    // ===== Методы обработки чата =====
    
    /// Собрать непрочитанные сообщения из чата
    std::vector<telegram::ITelegramClient::ChatMessage> collectUnreadMessages(int64_t chatId);
    
    /// Пометить сообщения как прочитанные
    void markMessagesRead(int64_t chatId, const std::vector<int64_t>& messageIds);
    
    /// Отправить действие "печатает"
    void sendTypingAction(int64_t chatId);
    
    /// Разбить ответ на несколько сообщений с задержками
    /// Возвращает вектор пар: {текст сообщения, задержка в секундах}
    std::vector<std::pair<std::string, double>> splitResponse(const std::string& fullResponse);
    
    /// Отправить ответ (одно или несколько сообщений)
    void sendReply(int64_t chatId, const std::vector<std::string>& responses);
    
    /// Проверить "втиснувшиеся" сообщения и обработать их
    bool processInsertMessages(int64_t chatId, int64_t fromChatId, 
                               const std::vector<int64_t>& newMessageIds);
};

} // namespace core
