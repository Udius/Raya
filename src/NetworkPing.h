// src/NetworkPing.h
#pragma once

namespace net {

/**
 * @brief Простая проверка соединения с Telegram DC через TCP-сокет.
 * Использует сырой socket API — НЕ зависит от TDLib кэша.
 * Возвращает true если TCP-соединение к одному из DC установлено.
 */
bool pingTelegramDc(int timeout_sec = 3);

} // namespace net
