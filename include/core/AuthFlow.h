// include/core/AuthFlow.h
#pragma once

#include <memory>
#include <atomic>
#include "telegram/ITelegramClient.h"
#include "telegram/TdConfig.h"
#include "common/ILogger.h"

namespace auth {

/**
 * @brief Блокирующая авторизация от начала до конца.
 *
 * Внутри:
 *   1. Подключается к TDLib через client->connect()
 *   2. Если уже залогинен (кэш сессии) — сразу возвращает true.
 *   3. Иначе циклически обрабатывает состояния:
 *      WaitingForPhoneNumber → запрос номера
 *      WaitingForCode        → запрос кода
 *      WaitingForPassword    → запрос 2FA пароля
 *      Error                 → возврат false
 *      LoggedIn              → возврат true
 *
 * При shutdownRequested == true (Ctrl+C) немедленно возвращает false.
 *
 * @param client     Telegram-клиент
 * @param tdConfig   Конфигурация для подключения
 * @param logger     Логгер
 * @param shutdownRequested Атомарный флаг завершения
 * @return true  — авторизация успешна, getAuthState() == LoggedIn
 * @return false — прервано пользователем или ошибка
 */
bool blockingAuthorize(std::shared_ptr<telegram::ITelegramClient> client,
                       const telegram::TdConfig& tdConfig,
                       std::shared_ptr<common::ILogger> logger,
                       std::atomic<bool>& shutdownRequested);

} // namespace auth