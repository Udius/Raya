// include/core/IMessageHandler.h
#pragma once

#include "event/Event.h"
#include "telegram/ITelegramClient.h"
#include <chrono>
#include <optional>
#include <string>
#include <vector>
#include <cstdint>
#include <future>

namespace core {

struct BatchMessage {
    std::string text;
    int64_t messageId = 0;
    std::chrono::system_clock::time_point timestamp;
    std::optional<telegram::UserInfo> sender;
};

/**
 * @brief Интерфейс обработчика событий.
 * Получает событие, возвращает текст ответа (или пустую строку, если ответ не требуется).
 */
class IMessageHandler {
public:
    virtual ~IMessageHandler() = default;

    /// Обработать событие и вернуть текст для отправки обратно.
    /// Возвращает пустую строку, если ответ не нужен.
    virtual std::string handle(const event::Event& event) = 0;

    /// Обработать массив сообщений от пользователя (асинхронно).
    /// Возвращает future, который нужно дождаться на шаге 8.
    virtual std::future<std::string> handleBatchAsync(int64_t chatId,
                                                       const std::vector<BatchMessage>& messages) = 0;
};

} // namespace core
