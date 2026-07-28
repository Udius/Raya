// src/AuthFlow.cpp
#include "core/AuthFlow.h"

#include <iostream>
#include <thread>
#include <chrono>
#include <algorithm>
#include <string>

namespace auth {

// ------------------------------------------------------------------
// Вспомогательные функции
// ------------------------------------------------------------------

static std::string stateToString(telegram::AuthState state) {
    switch (state) {
        case telegram::AuthState::LoggedOut:             return "LoggedOut";
        case telegram::AuthState::WaitingForPhoneNumber: return "WaitingForPhoneNumber";
        case telegram::AuthState::WaitingForCode:        return "WaitingForCode";
        case telegram::AuthState::WaitingForPassword:    return "WaitingForPassword";
        case telegram::AuthState::LoggedIn:              return "LoggedIn";
        case telegram::AuthState::Error:                 return "Error";
    }
    return "Unknown";
}

/// Очищает строку от пробелов и дефисов.
static void trimInput(std::string& s) {
    s.erase(std::remove_if(s.begin(), s.end(), ::isspace), s.end());
    s.erase(std::remove(s.begin(), s.end(), '-'), s.end());
}

/// Читает строку из std::cin. Возвращает false при EOF/fail или shutdownRequested.
static bool readLine(std::string& out, std::atomic<bool>& shutdownRequested) {
    std::getline(std::cin, out);
    if (std::cin.eof() || std::cin.fail() || shutdownRequested.load()) {
        return false;
    }
    return true;
}

/**
 * Ждёт, пока getAuthState() выйдет за пределы expectedStates.
 * Поллинг каждые 100 мс, максимум 30 секунд (для устойчивости к сетевым флапам).
 *
 * Возвращает итоговое состояние. Если состояние не изменилось за таймаут —
 * возвращается текущее (т.е. одно из expectedStates).
 */
static telegram::AuthState waitStateLeave(
        std::shared_ptr<telegram::ITelegramClient> client,
        std::atomic<bool>& shutdownRequested,
        std::shared_ptr<common::ILogger> logger,
        telegram::AuthState s1,
        telegram::AuthState s2,
        int maxWaitMs = 30000)
{
    for (int i = 0; i < maxWaitMs / 100; i++) {
        if (shutdownRequested.load()) return client->getAuthState();
        auto s = client->getAuthState();
        if (s != s1 && s != s2) return s;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    logger->warn("State did not change within " +
                 std::to_string(maxWaitMs / 1000) + "s, likely network issue");
    return client->getAuthState();
}

// ------------------------------------------------------------------
// Основная функция
// ------------------------------------------------------------------

bool blockingAuthorize(std::shared_ptr<telegram::ITelegramClient> client,
                       const telegram::TdConfig& tdConfig,
                       std::shared_ptr<common::ILogger> logger,
                       std::atomic<bool>& shutdownRequested) {

    // ---- Этап 1: Подключение к TDLib ----
    logger->info("Connecting to Telegram...");
    try {
        auto future = client->connect(tdConfig);
        auto status = future.wait_for(std::chrono::seconds(15));
        if (status == std::future_status::timeout) {
            logger->error("Connection timeout — no network to Telegram servers");
            return false;
        }
        future.get();
    } catch (const std::exception& e) {
        logger->error("Failed to connect: " + std::string(e.what()));
        return false;
    }

    if (shutdownRequested.load()) return false;

    // После connect() TDLib мог сразу залогиниться (кэш сессии)
    if (client->getAuthState() == telegram::AuthState::LoggedIn) {
        logger->info("Already logged in (cached session).");
        return true;
    }

    logger->info("Authorization required. Current state: " +
                 stateToString(client->getAuthState()));

    // ---- Этап 2: Цикл авторизации ----
    while (!shutdownRequested.load()) {
        auto state = client->getAuthState();

        // --- WaitingForPhoneNumber / LoggedOut ---
        if (state == telegram::AuthState::WaitingForPhoneNumber ||
            state == telegram::AuthState::LoggedOut) {

            std::cout << "\n--- Ввод номера телефона ---\n"
                      << "Введите номер в формате +79123456789: " << std::flush;
            std::string phone;
            if (!readLine(phone, shutdownRequested)) return false;
            trimInput(phone);

            logger->info("Sending phone number...");
            try {
                client->login(phone); // просто отправляем запрос, не ждём ответа
            } catch (const std::exception& e) {
                logger->warn("Failed to send phone number: " + std::string(e.what()));
                continue;
            }

            // Даём TDLib время обработать updateAuthorizationState
            std::this_thread::sleep_for(std::chrono::milliseconds(300));

            // Ждём ухода из WaitingForPhoneNumber / LoggedOut
            auto newState = waitStateLeave(client, shutdownRequested, logger,
                telegram::AuthState::WaitingForPhoneNumber,
                telegram::AuthState::LoggedOut);

            if (newState == telegram::AuthState::WaitingForPhoneNumber ||
                newState == telegram::AuthState::LoggedOut) {
                // Состояние не изменилось — сеть флапнула и TDLib сбросил состояние
                logger->warn("Phone submission did not complete (network issue). "
                             "Please re-enter your phone number.");
            }
            continue;
        }

        // --- WaitingForCode ---
        if (state == telegram::AuthState::WaitingForCode) {
            std::cout << "\n--- Ввод кода ---\n"
                      << "Введите код из SMS/Telegram: " << std::flush;
            std::string code;
            if (!readLine(code, shutdownRequested)) return false;
            trimInput(code);

            logger->info("Sending auth code...");
            try {
                client->setAuthCode(code); // просто отправляем запрос, не ждём ответа
            } catch (const std::exception& e) {
                logger->warn("Failed to send code: " + std::string(e.what()));
                continue;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(300));

            auto newState = waitStateLeave(client, shutdownRequested, logger,
                telegram::AuthState::WaitingForCode,
                telegram::AuthState::WaitingForCode);

            if (newState == telegram::AuthState::WaitingForCode) {
                logger->warn("Code verification did not complete (network issue). "
                             "Please re-enter the code.");
            }
            continue;
        }

        // --- WaitingForPassword (2FA) ---
        if (state == telegram::AuthState::WaitingForPassword) {
            std::cout << "\n--- 2FA пароль ---\n"
                      << "Введите пароль двухфакторной аутентификации: " << std::flush;
            std::string password;
            if (!readLine(password, shutdownRequested)) return false;

            logger->info("Sending 2FA password...");
            try {
                client->setPassword(password); // просто отправляем запрос, не ждём ответа
            } catch (const std::exception& e) {
                logger->warn("Failed to send password: " + std::string(e.what()));
                continue;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(300));

            auto newState = waitStateLeave(client, shutdownRequested, logger,
                telegram::AuthState::WaitingForPassword,
                telegram::AuthState::WaitingForPassword);

            if (newState == telegram::AuthState::WaitingForPassword) {
                logger->warn("Password verification did not complete (network issue). "
                             "Please re-enter the password.");
            }
            continue;
        }

        // --- LoggedIn ---
        if (state == telegram::AuthState::LoggedIn) {
            logger->info("Authorization successful!");
            return true;
        }

        // --- Error ---
        if (state == telegram::AuthState::Error) {
            logger->error("Authorization error. Please restart the application.");
            return false;
        }

        // Неизвестное состояние — небольшая пауза
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    // Вышли по shutdownRequested
    return false;
}

} // namespace auth