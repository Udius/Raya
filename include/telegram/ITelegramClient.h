// include/telegram/ITelegramClient.h
#pragma once

#include <functional>
#include <future>
#include <string>
#include <vector>
#include <cstdint>
#include "Message.h"
#include "AuthState.h"
#include "ChatInfo.h"
#include "TdConfig.h"
#include "RetryPolicy.h"

namespace telegram {

struct UserInfo {
    int64_t id = 0;
    std::string first_name;
    std::string last_name;
    std::string username;
};

template<typename T>
using AFuture = std::future<T>; // заглушка, может быть заменена на свой тип с корутинами

/**
 * @brief Интерфейс Telegram-клиента с полной функциональностью.
 */
class ITelegramClient {
public:
    virtual ~ITelegramClient() = default;

    // ----- Управление подключением -----
    virtual AFuture<void> connect(const TdConfig& config) = 0;
    virtual AFuture<void> disconnect() = 0;
    virtual AFuture<void> logout() = 0;

    // ----- Авторизация -----
    virtual AFuture<void> login(const std::string& phoneNumber) = 0;
    virtual AFuture<void> setAuthCode(const std::string& code) = 0;
    virtual AFuture<void> setPassword(const std::string& password) = 0;

    // ----- Отправка и управление сообщениями -----
    virtual AFuture<MessageResult> sendMessage(int64_t chatId, const std::string& text) = 0;
    virtual AFuture<void> editMessage(int64_t chatId, int64_t messageId, const std::string& newText) = 0;
    virtual AFuture<void> deleteMessage(int64_t chatId, int64_t messageId) = 0;
    virtual AFuture<void> markMessagesRead(int64_t chatId, int64_t firstMessageId) = 0;

    // ----- Просмотр сообщений (отметить как прочитанные) -----
    virtual AFuture<void> viewMessages(int64_t chatId, const std::vector<int64_t>& messageIds, bool forceRead) = 0;

    // ----- Пересылка сообщений -----
    virtual AFuture<void> forwardMessages(int64_t chatId, int64_t fromChatId, const std::vector<int64_t>& messageIds, bool removeCaption) = 0;

    // ----- Отправка копии сообщения (reply via copy) -----
    virtual AFuture<MessageResult> sendMessageCopy(int64_t chatId, int64_t messageId) = 0;

    // ----- Чат-действие (отправить action: typing, typing_for_contact, etc.) -----
    virtual AFuture<void> sendChatAction(int64_t chatId, const std::string& actionType) = 0;
    
    // ----- Отмена чат-действия (отменить "печатает") -----
    virtual AFuture<void> cancelChatAction(int64_t chatId) = 0;

    // ----- Получение информации о чате (с unread_count) -----
    virtual AFuture<ChatInfo> getChat(int64_t chatId) = 0;

    // ----- Получение информации о пользователе по его идентификатору -----
    virtual AFuture<UserInfo> getUser(int64_t userId) = 0;

    // ----- Получение списка чатов -----
    virtual AFuture<std::vector<ChatInfo>> getChats(int limit, int offset) = 0;

    // ----- Получение истории чата (с ID сообщений) -----
    struct ChatMessage {
        int64_t id = 0;
        std::string text;
        // Ноль означает, что отправитель не является пользователем (например, чат или канал).
        int64_t senderUserId = 0;
        int64_t date = 0; // Unix-время в секундах.
    };
    virtual AFuture<std::vector<ChatMessage>> getChatHistory(int64_t chatId, int limit) = 0;

    // ----- Получение только непрочитанных сообщений чата -----
    virtual AFuture<std::vector<ChatMessage>> getUnreadMessages(int64_t chatId, int limit) = 0;

    // ----- Открытие/закрытие чата -----
    virtual AFuture<void> openChat(int64_t chatId) = 0;
    virtual AFuture<void> closeChat(int64_t chatId) = 0;

    // ----- Реакции на сообщения -----
    virtual AFuture<void> addMessageReaction(int64_t chatId, int64_t messageId, const std::string& reactionType) = 0;

    // ----- Получение данных -----
    virtual AFuture<std::vector<ChatInfo>> getChats() = 0;

    // ----- События -----
    using MessageCallback = std::function<void(int64_t chatId, int64_t messageId, const std::string& text)>;
    using DeliveryCallback = std::function<void(int64_t messageId, MessageStatus status)>;
    using AuthStateCallback = std::function<void(AuthState newState)>;

    virtual std::uint64_t addMessageListener(MessageCallback callback) = 0;
    virtual void removeMessageListener(std::uint64_t listenerId) = 0;
    virtual void onMessageDelivered(DeliveryCallback callback) = 0;
    virtual void onAuthStateChanged(AuthStateCallback callback) = 0;

    // ----- Состояние -----
    virtual AuthState getAuthState() const = 0;
    virtual bool isConnected() const = 0;

    // ----- Проверка соединения -----
    /// Проверка связи с серверами Telegram (возвращает true при реальном подключении)
    virtual AFuture<bool> ping() = 0;

    // ----- Настройка политики повторных попыток -----
    virtual void setRetryPolicy(const RetryPolicy& policy) = 0;

    // ----- Дополнительно: проверка закреплённого чата (для фильтрации) -----
    virtual bool isChatPinned(int64_t chatId) const { return false; }
};

} // namespace telegram
