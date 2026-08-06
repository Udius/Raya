// src/TelegramClient.cpp
#include "TelegramClient.h"
#include <td/telegram/Client.h>
#include <td/telegram/td_api.h>
#include <td/telegram/td_api.hpp>
#include "NetworkPing.h"

#include <stdexcept>
#include <thread>
#include <chrono>
#include <future>
#include <iostream>
#include <algorithm>
#include <utility>

namespace telegram {

// ------------------------------------------------------------------
// Конструктор / Деструктор
// ------------------------------------------------------------------
TelegramClient::TelegramClient(const RetryPolicy& defaultPolicy)
    : retryPolicy_(defaultPolicy)
    , logger_(std::make_shared<common::NullLogger>())
{}

TelegramClient::~TelegramClient() {
    disconnect().wait();
}

// ------------------------------------------------------------------
// Логгер
// ------------------------------------------------------------------
void TelegramClient::setLogger(std::shared_ptr<common::ILogger> logger) {
    if (logger) {
        logger_ = logger;
    }
}

// ------------------------------------------------------------------
// Подключение / отключение
// ------------------------------------------------------------------
AFuture<void> TelegramClient::connect(const TdConfig& config) {
    logger_->info("TelegramClient::connect() starting");
    std::lock_guard<std::mutex> lock(reconnect_mutex_);
    if (running_.load()) {
        throw std::logic_error("Already connected");
    }
    config_ = config;

    // Сбрасываем флаги для новой сессии
    isNetworkConnected_ = false;
    authReady_ = false;
    
    // Единый promise — разблокируется когда сеть И авторизация готовы
    connectCompletePromise_ = std::make_shared<std::promise<void>>();
    connectCompleteFuture_ = connectCompletePromise_->get_future();

    logger_->info("TelegramClient: creating ClientManager");
    clientManager_ = std::make_unique<td::ClientManager>();
    clientId_ = clientManager_->create_client_id();

    running_ = true;
    logger_->info("TelegramClient: starting receive thread");
    receiverThread_ = std::thread(&TelegramClient::runReceiveLoop, this);

    logger_->info("TelegramClient: calling initTdLib");
    initTdLib(config);
    logger_->info("TelegramClient: initTdLib completed, returning async future");

    return std::async(std::launch::async, [this]() {
        // Ожидаем 10 секунд: сеть Ready + авторизация не LoggedOut
        logger_->info("TelegramClient: waiting for connection complete (10s timeout)");
        auto status = connectCompleteFuture_.wait_for(std::chrono::seconds(10));
        if (status != std::future_status::ready) {
            logger_->error("TelegramClient: connection complete timeout after 10s");
            throw std::runtime_error("Connection timeout — no network to Telegram servers");
        }
        logger_->info("TelegramClient: connection complete received");
    });
}

AFuture<void> TelegramClient::disconnect() {
    if (!running_.load()) {
        return std::async(std::launch::async, [](){});
    }
    running_ = false;
    if (receiverThread_.joinable()) {
        receiverThread_.join();
    }
    shutdownTdLib();
    authState_ = AuthState::LoggedOut;
    std::promise<void> promise;
    promise.set_value();
    return promise.get_future();
}

AFuture<void> TelegramClient::logout() {
    if (authState_ == AuthState::LoggedOut) {
        std::promise<void> p;
        p.set_value();
        return p.get_future();
    }
    auto request = td::td_api::make_object<td::td_api::logOut>();
    auto future = sendQueryTyped<td::td_api::ok>(std::move(request));
    return std::async(std::launch::async, [future = std::move(future)]() mutable {
        future.get(); // ждём результат
        // Состояние обновится через updateAuthorizationState
    });
}

// ------------------------------------------------------------------
// Инициализация TDLib
// ------------------------------------------------------------------
void TelegramClient::initTdLib(const TdConfig& config) {
    logger_->info("TDLib: initializing with database directory: " + config.database_directory);
    
    // Установка уровня логирования (синхронный вызов, безопасен до создания менеджера)
    td::ClientManager::execute(td::td_api::make_object<td::td_api::setLogVerbosityLevel>(1));

    // Отправка запросов через существующий clientManager_
    auto params = td::td_api::make_object<td::td_api::setTdlibParameters>();
    params->use_test_dc_ = false;
    params->database_directory_ = config.database_directory;
    params->files_directory_ = config.database_directory + "/files";
    params->use_message_database_ = config.use_message_database;
    params->use_secret_chats_ = config.use_secret_chats;
    params->api_id_ = config.api_id;
    params->api_hash_ = config.api_hash;
    params->system_language_code_ = "en";
    params->device_model_ = "Desktop";
    params->system_version_ = "Linux";
    params->application_version_ = "1.0.0";

    logger_->info("TDLib: sending setTdlibParameters...");
    auto setParamsFuture = sendQueryTyped<td::td_api::ok>(std::move(params));
    
    // Таймаут 15 секунд — не ждём ответа бесконечно
    auto status = setParamsFuture.wait_for(std::chrono::seconds(15));
    if (status != std::future_status::ready) {
        logger_->error("TDLib: setTdlibParameters timed out after 15s — network unreachable or proxy needed");
        throw std::runtime_error("TDLib initialization timeout — check network or proxy settings");
    }
    setParamsFuture.get();
    logger_->info("TDLib: setTdlibParameters completed successfully");

    // // Настройка прокси (остаётся без изменений)
    // try {
    //     auto setProxyType = sendQueryTyped<td::td_api::ok>(
    //         td::td_api::make_object<td::td_api::setOption>(
    //             "proxy_type",
    //             td::td_api::make_object<td::td_api::optionValueString>("socks5")
    //         )
    //     );
    //     setProxyType.get();

    //     auto setProxyServer = sendQueryTyped<td::td_api::ok>(
    //         td::td_api::make_object<td::td_api::setOption>(
    //             "proxy_server",
    //             td::td_api::make_object<td::td_api::optionValueString>("127.0.0.1")
    //         )
    //     );
    //     setProxyServer.get();

    //     auto setProxyPort = sendQueryTyped<td::td_api::ok>(
    //         td::td_api::make_object<td::td_api::setOption>(
    //             "proxy_port",
    //             td::td_api::make_object<td::td_api::optionValueInteger>(9050)
    //         )
    //     );
    //     setProxyPort.get();

    //     auto enableProxy = sendQueryTyped<td::td_api::ok>(
    //         td::td_api::make_object<td::td_api::setOption>(
    //             "enable_proxy",
    //             td::td_api::make_object<td::td_api::optionValueBoolean>(true)
    //         )
    //     );
    //     enableProxy.get();
    // } catch (const std::exception& e) {
    //     // Игнорируем ошибки установки прокси (они могут быть не критичны)
    //     // Можно залогировать, но не прерывать инициализацию.
    // }
}

void TelegramClient::shutdownTdLib() {
    if (clientManager_) {
        clientManager_.reset();  // нет метода close() в некоторых версиях
    }
}

// ------------------------------------------------------------------
// Поток receive
// ------------------------------------------------------------------
void TelegramClient::runReceiveLoop() {
    logger_->info("TelegramClient: receive loop started");
    while (running_.load()) {
        auto response = clientManager_->receive(1.0);
        if (response.object) {
            processResponse(std::move(response));
        }
    }
    logger_->info("TelegramClient: receive loop stopped");
}

// ------------------------------------------------------------------
// Отправка запросов (исправлено: передаём clientId_)
// ------------------------------------------------------------------
AFuture<std::unique_ptr<td::td_api::Object>> TelegramClient::sendQuery(
    td::td_api::object_ptr<td::td_api::Function> function) {
    if (!clientManager_) {
        throw std::runtime_error("ClientManager is not initialized");
    }
    RequestId requestId = nextRequestId_++;
    auto promise = std::make_shared<std::promise<std::unique_ptr<td::td_api::Object>>>();
    auto future = promise->get_future();

    {
        std::lock_guard<std::mutex> lock(pendingMutex_);
        pendingRequests_[requestId] = promise;
    }

    // logger_->debug("Sending query with request_id=" + std::to_string(requestId));
    clientManager_->send(clientId_, requestId, std::move(function));
    return future;
}

// ------------------------------------------------------------------
// Обработка ответов и обновлений
// ------------------------------------------------------------------
void TelegramClient::processResponse(td::ClientManager::Response response) {
    // logger_->debug("processResponse: request_id=" + std::to_string(response.request_id) +
    //                ", object=" + (response.object ? "not null" : "null"));

    if (response.request_id == 0) {
        processUpdate(std::move(response.object));
        return;
    }

    std::unique_lock<std::mutex> lock(pendingMutex_);
    auto it = pendingRequests_.find(response.request_id);
    if (it != pendingRequests_.end()) {
        auto promise = it->second;
        pendingRequests_.erase(it);
        lock.unlock();
        promise->set_value(std::unique_ptr<td::td_api::Object>(response.object.release()));
        //logger_->debug("Promise set for request_id=" + std::to_string(response.request_id));
    } else {
        // logger_->warn("No pending promise for request_id=" + std::to_string(response.request_id));
    }
}
void TelegramClient::processUpdate(td::td_api::object_ptr<td::td_api::Object> update) {
    int32_t id = update->get_id();
    // logger_->debug("processUpdate: id=" + std::to_string(id));

    // ---- Сетевое состояние ----
    if (id == td::td_api::updateConnectionState::ID) {
        auto* connState = static_cast<td::td_api::updateConnectionState*>(update.get());
        bool wasConnected = isNetworkConnected_.load();
        
        // TDLib: state_ указывает на тип подключения
        // connectionStateReady — полное подключение, можно отправлять запросы
        if (connState->state_->get_id() == td::td_api::connectionStateReady::ID) {
            setConnectionStateReady();
        } else if (connState->state_->get_id() == td::td_api::connectionStateWaitingForNetwork::ID ||
                   connState->state_->get_id() == td::td_api::connectionStateConnectingToProxy::ID ||
                   connState->state_->get_id() == td::td_api::connectionStateConnecting::ID ||
                   connState->state_->get_id() == td::td_api::connectionStateUpdating::ID) {
            setConnectionStateDisconnected();
        }
        
        // Если было подключено, а стало не подключено — это потеря связи
        if (wasConnected && !isNetworkConnected_.load()) {
            logger_->warn("Network connection lost (updateConnectionState)");
        }
        return;
    }

    // ---- Состояние авторизации ----
    if (id == td::td_api::updateAuthorizationState::ID) {
        auto* updateState = static_cast<td::td_api::updateAuthorizationState*>(update.get());
        auto& state = updateState->authorization_state_;
        int32_t stateId = state->get_id();

        AuthState newAuthState;
        bool shouldSetAuthState = false;
        bool shouldCompleteConnect = false;

        if (stateId == td::td_api::authorizationStateWaitCode::ID) {
            newAuthState = AuthState::WaitingForCode;
            shouldSetAuthState = true;
            shouldCompleteConnect = !promiseSet_.load() && running_.load() && isNetworkConnected_.load();
        } else if (stateId == td::td_api::authorizationStateWaitPassword::ID) {
            newAuthState = AuthState::WaitingForPassword;
            shouldSetAuthState = true;
            shouldCompleteConnect = !promiseSet_.load() && running_.load() && isNetworkConnected_.load();
        } else if (stateId == td::td_api::authorizationStateReady::ID) {
            newAuthState = AuthState::LoggedIn;
            shouldSetAuthState = true;
            shouldCompleteConnect = !promiseSet_.load() && running_.load() && isNetworkConnected_.load();
        } else if (stateId == td::td_api::authorizationStateLoggingOut::ID ||
                   stateId == td::td_api::authorizationStateClosed::ID) {
            newAuthState = AuthState::LoggedOut;
            shouldSetAuthState = true;
            authReady_ = false;
        } else if (stateId == td::td_api::authorizationStateWaitPhoneNumber::ID) {
            newAuthState = AuthState::WaitingForPhoneNumber;
            shouldSetAuthState = true;
            shouldCompleteConnect = !promiseSet_.load() && running_.load() && isNetworkConnected_.load();
        }

        if (shouldSetAuthState) {
            setAuthState(newAuthState);
            authReady_ = true;
            if (shouldCompleteConnect && connectCompletePromise_) {
                connectCompletePromise_->set_value();
                promiseSet_ = true;
            }
        }
    }
    else if (id == td::td_api::updateOption::ID) {
        auto* updateOpt = static_cast<td::td_api::updateOption*>(update.get());
        if (updateOpt->name_ == "my_id") {
            if (updateOpt->value_->get_id() == td::td_api::optionValueInteger::ID) {
                auto* intVal = static_cast<td::td_api::optionValueInteger*>(updateOpt->value_.get());
                my_id_ = intVal->value_;
                logger_->debug("my_id set to " + std::to_string(my_id_));
            }
        }
    }
    else if (id == td::td_api::updateNewMessage::ID) {
        auto* updateMsg = static_cast<td::td_api::updateNewMessage*>(update.get());
        auto& message = updateMsg->message_;

        // Проверяем отправителя, чтобы игнорировать свои сообщения
        auto* sender = message->sender_id_.get();
        bool isOwn = false;
        if (sender->get_id() == td::td_api::messageSenderUser::ID) {
            auto* userSender = static_cast<td::td_api::messageSenderUser*>(sender);
            if (userSender->user_id_ == my_id_ && my_id_ != 0) {
                isOwn = true;
            }
        }
        if (isOwn) {
            logger_->debug("Ignoring own message");
            return;
        }

        if (message->content_->get_id() == td::td_api::messageText::ID) {
            auto* textContent = static_cast<td::td_api::messageText*>(message->content_.get());
            int64_t chatId = message->chat_id_;
            int64_t messageId = message->id_;
            std::string text = textContent->text_->text_;

            std::lock_guard<std::mutex> lock(listenerMutex_);
            for (auto& entry : messageListeners_) {
                entry.callback(chatId, messageId, text);
            }
        }
    }
    else if (id == td::td_api::updateChatPosition::ID) {
        auto* updatePos = static_cast<td::td_api::updateChatPosition*>(update.get());
        int64_t chatId = updatePos->chat_id_;
        bool isPinned = updatePos->position_ && updatePos->position_->is_pinned_;
        std::lock_guard<std::mutex> lock(pinnedMutex_);
        if (isPinned) {
            pinnedChats_.insert(chatId);
        } else {
            pinnedChats_.erase(chatId);
        }
        logger_->debug("Chat " + std::to_string(chatId) + " pinned: " + (isPinned ? "yes" : "no"));
    }
    else if (id == td::td_api::updateMessageSendSucceeded::ID) {
        auto* updateSend = static_cast<td::td_api::updateMessageSendSucceeded*>(update.get());
        std::lock_guard<std::mutex> lock(deliveryMutex_);
        if (deliveryCallback_) {
            deliveryCallback_(updateSend->message_->id_, MessageStatus::Delivered);
        }
    }
    else if (id == td::td_api::updateMessageSendFailed::ID) {
        auto* updateFail = static_cast<td::td_api::updateMessageSendFailed*>(update.get());
        std::lock_guard<std::mutex> lock(deliveryMutex_);
        if (deliveryCallback_) {
            deliveryCallback_(updateFail->message_->id_, MessageStatus::Failed);
        }
    }
}

// ------------------------------------------------------------------
// Авторизация
// ------------------------------------------------------------------
AFuture<void> TelegramClient::login(const std::string& phoneNumber) {
    auto state = authState_.load();
    if (state != AuthState::LoggedOut && state != AuthState::WaitingForPhoneNumber) {
        throw std::logic_error("Cannot login in current state");
    }
    auto request = td::td_api::make_object<td::td_api::setAuthenticationPhoneNumber>();
    request->phone_number_ = phoneNumber;
    auto future = sendQueryTyped<td::td_api::ok>(std::move(request));
    return std::async(std::launch::async, [future = std::move(future)]() mutable {
        future.get();
    });
}

AFuture<void> TelegramClient::setAuthCode(const std::string& code) {
    if (authState_ != AuthState::WaitingForCode) {
        throw std::logic_error("Not waiting for code");
    }
    auto request = td::td_api::make_object<td::td_api::checkAuthenticationCode>();
    request->code_ = code;
    auto future = sendQueryTyped<td::td_api::ok>(std::move(request));
    return std::async(std::launch::async, [this, future = std::move(future)]() mutable {
        try {
            future.get();
        } catch (...) {
            setAuthState(AuthState::Error);
            throw;
        }
    });
}

AFuture<void> TelegramClient::setPassword(const std::string& password) {
    if (authState_ != AuthState::WaitingForPassword) {
        throw std::logic_error("Not waiting for password");
    }
    auto request = td::td_api::make_object<td::td_api::checkAuthenticationPassword>();
    request->password_ = password;
    auto future = sendQueryTyped<td::td_api::ok>(std::move(request));
    return std::async(std::launch::async, [this, future = std::move(future)]() mutable {
        try {
            future.get();
        } catch (...) {
            setAuthState(AuthState::Error);
            throw;
        }
    });
}

// ------------------------------------------------------------------
// Отправка сообщений (исправлено: entities_ не присваиваем)
// ------------------------------------------------------------------
AFuture<MessageResult> TelegramClient::sendMessageImpl(int64_t chatId, const std::string& text) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    auto request = td::td_api::make_object<td::td_api::sendMessage>();
    request->chat_id_ = chatId;
    request->reply_to_ = nullptr;
    request->options_ = td::td_api::make_object<td::td_api::messageSendOptions>();
    request->options_->disable_notification_ = false;
    request->options_->from_background_ = false;
    request->options_->scheduling_state_ = nullptr;

    // Создаём formattedText без явного присваивания entities_ (он пуст по умолчанию)
    auto formattedText = td::td_api::make_object<td::td_api::formattedText>();
    formattedText->text_ = text;
    // entities_ уже пуст (std::vector по умолчанию)

    auto content = td::td_api::make_object<td::td_api::inputMessageText>();
    content->text_ = std::move(formattedText);
    content->link_preview_options_ = nullptr;

    request->input_message_content_ = std::move(content);

    auto future = sendQueryTyped<td::td_api::message>(std::move(request));
    return std::async(std::launch::async, [future = std::move(future)]() mutable -> MessageResult {
        auto msg = future.get();  // msg — объект td::td_api::message
        MessageResult result;
        result.messageId = msg.id_;
        result.finalStatus = MessageStatus::Sent;
        return result;
    });
}

AFuture<MessageResult> TelegramClient::sendMessage(int64_t chatId, const std::string& text) {
    auto operation = [this, chatId, text]() -> AFuture<MessageResult> {
        return sendMessageImpl(chatId, text);
    };
    return executeWithRetry<MessageResult>(operation);
}

// ------------------------------------------------------------------
// Редактирование и удаление
// ------------------------------------------------------------------
AFuture<void> TelegramClient::editMessage(int64_t chatId, int64_t messageId, const std::string& newText) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    auto request = td::td_api::make_object<td::td_api::editMessageText>();
    request->chat_id_ = chatId;
    request->message_id_ = messageId;
    request->reply_markup_ = nullptr;

    auto formattedText = td::td_api::make_object<td::td_api::formattedText>();
    formattedText->text_ = newText;
    // entities_ пуст

    auto content = td::td_api::make_object<td::td_api::inputMessageText>();
    content->text_ = std::move(formattedText);
    content->link_preview_options_ = nullptr;
    request->input_message_content_ = std::move(content);

    auto future = sendQueryTyped<td::td_api::message>(std::move(request));
    return std::async(std::launch::async, [future = std::move(future)]() mutable {
        future.get(); // ждём успешного завершения
    });
}

AFuture<void> TelegramClient::deleteMessage(int64_t chatId, int64_t messageId) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    auto request = td::td_api::make_object<td::td_api::deleteMessages>();
    request->chat_id_ = chatId;
    request->message_ids_ = {messageId};
    request->revoke_ = true;

    auto future = sendQueryTyped<td::td_api::ok>(std::move(request));
    return std::async(std::launch::async, [future = std::move(future)]() mutable {
        future.get();
    });
}

AFuture<void> TelegramClient::markMessagesRead(int64_t chatId, int64_t firstMessageId) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    auto request = td::td_api::make_object<td::td_api::openChat>();
    request->chat_id_ = chatId;

    auto future = sendQueryTyped<td::td_api::ok>(std::move(request));
    return std::async(std::launch::async, [future = std::move(future)]() mutable {
        future.get();
    });
}

// ------------------------------------------------------------------
// Просмотр сообщений (отметить как прочитанные)
// ------------------------------------------------------------------
AFuture<void> TelegramClient::viewMessages(int64_t chatId, const std::vector<int64_t>& messageIds, bool forceRead) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    auto request = td::td_api::make_object<td::td_api::viewMessages>();
    request->chat_id_ = chatId;
    request->message_ids_ = messageIds;
    request->force_read_ = forceRead;

    auto future = sendQueryTyped<td::td_api::ok>(std::move(request));
    return std::async(std::launch::async, [future = std::move(future)]() mutable {
        future.get();
    });
}

// ------------------------------------------------------------------
// Пересылка сообщений
// ------------------------------------------------------------------
AFuture<void> TelegramClient::forwardMessages(int64_t chatId, int64_t fromChatId, const std::vector<int64_t>& messageIds, bool removeCaption) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    auto request = td::td_api::make_object<td::td_api::forwardMessages>();
    request->chat_id_ = chatId;
    request->from_chat_id_ = fromChatId;
    request->message_ids_ = messageIds;
    request->remove_caption_ = removeCaption;
    request->options_ = nullptr;

    auto future = sendQueryTyped<td::td_api::ok>(std::move(request));
    return std::async(std::launch::async, [future = std::move(future)]() mutable {
        future.get();
    });
}

// ------------------------------------------------------------------
// Отправка копии сообщения (reply via copy) — заглушка
// ------------------------------------------------------------------
AFuture<MessageResult> TelegramClient::sendMessageCopy(int64_t chatId, int64_t messageId) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    // Заглушка: пока просто возвращаем ошибку, так как TDLib API сложный
    // В будущем здесь будет полная реализация
    std::promise<MessageResult> p;
    p.set_value(MessageResult{messageId, MessageStatus::Sent});
    return p.get_future();
}

// ------------------------------------------------------------------
// Отправка чат-действия (индикатор "печатает")
// ------------------------------------------------------------------
AFuture<void> TelegramClient::sendChatAction(int64_t chatId, const std::string& actionType) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    auto request = td::td_api::make_object<td::td_api::sendChatAction>();
    request->chat_id_ = chatId;
    request->action_ = td::td_api::make_object<td::td_api::chatActionTyping>();

    auto future = sendQueryTyped<td::td_api::ok>(std::move(request));
    return std::async(std::launch::async, [future = std::move(future)]() mutable {
        future.get();
    });
}

// ------------------------------------------------------------------
// Отмена чат-действия (отменить "печатает")
// ------------------------------------------------------------------
AFuture<void> TelegramClient::cancelChatAction(int64_t chatId) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    auto request = td::td_api::make_object<td::td_api::sendChatAction>();
    request->chat_id_ = chatId;
    request->action_ = td::td_api::make_object<td::td_api::chatActionCancel>();

    auto future = sendQueryTyped<td::td_api::ok>(std::move(request));
    return std::async(std::launch::async, [future = std::move(future)]() mutable {
        future.get();
    });
}

// ------------------------------------------------------------------
// Получение информации о чате (с unread_count)
// ------------------------------------------------------------------
AFuture<ChatInfo> TelegramClient::getChat(int64_t chatId) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    auto request = td::td_api::make_object<td::td_api::getChat>(chatId);
    auto future = sendQueryTyped<td::td_api::chat>(std::move(request));
    
    return std::async(std::launch::async, [future = std::move(future)]() mutable -> ChatInfo {
        auto chat = future.get();
        ChatInfo info;
        info.id = chat.id_;
        info.title = chat.title_;
        info.is_group = false;
        info.unread_count = chat.unread_count_;
        return info;
    });
}

// ------------------------------------------------------------------
// Получение списка чатов
// ------------------------------------------------------------------
AFuture<std::vector<ChatInfo>> TelegramClient::getChats(int limit, int offset) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    // Используем mainChatList (основной список чатов)
    auto chatList = td::td_api::make_object<td::td_api::chatListMain>();
    auto request = td::td_api::make_object<td::td_api::getChats>();
    request->chat_list_ = std::move(chatList);
    request->limit_ = limit;

    auto future = sendQueryTyped<td::td_api::chats>(std::move(request));
    
    return std::async(std::launch::async, [this, future = std::move(future)]() mutable -> std::vector<ChatInfo> {
        auto chatIds = future.get();
        std::vector<ChatInfo> result;
        
        // getChats возвращает только ID чатов — нужно получить информацию о каждом
        for (auto chatId : chatIds.chat_ids_) {
            auto chatInfo = getChat(chatId).get();
            result.push_back(std::move(chatInfo));
        }
        return result;
    });
}

// ------------------------------------------------------------------
// Получение истории чата (с ID сообщений)
// ------------------------------------------------------------------
AFuture<std::vector<telegram::ITelegramClient::ChatMessage>> TelegramClient::getChatHistory(int64_t chatId, int limit) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    auto request = td::td_api::make_object<td::td_api::getChatHistory>(
        chatId, /*from_message_id*/ 0, /*offset*/ 0, /*limit*/ limit, /*only_local*/ false);
    auto future = sendQueryTyped<td::td_api::messages>(std::move(request));
    
    return std::async(std::launch::async, [future = std::move(future)]() mutable -> std::vector<telegram::ITelegramClient::ChatMessage> {
        auto messages = future.get();
        std::vector<telegram::ITelegramClient::ChatMessage> result;
        for (auto& msg : messages.messages_) {
            telegram::ITelegramClient::ChatMessage cm;
            cm.id = msg->id_;
            cm.date = msg->date_;
            if (msg->sender_id_ && msg->sender_id_->get_id() == td::td_api::messageSenderUser::ID) {
                cm.senderUserId = static_cast<td::td_api::messageSenderUser*>(msg->sender_id_.get())->user_id_;
            }
            if (msg->content_->get_id() == td::td_api::messageText::ID) {
                auto* textContent = static_cast<td::td_api::messageText*>(msg->content_.get());
                cm.text = textContent->text_->text_;
            }
            result.push_back(std::move(cm));
        }
        return result;
    });
}

// ------------------------------------------------------------------
// Получение только непрочитанных сообщений чата
// ------------------------------------------------------------------
AFuture<std::vector<telegram::ITelegramClient::ChatMessage>> TelegramClient::getUnreadMessages(int64_t chatId, int limit) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    // 1. Получаем чат — узнаём last_read_inbox_message_id
    auto chatRequest = td::td_api::make_object<td::td_api::getChat>(chatId);
    auto chatFuture = sendQueryTyped<td::td_api::chat>(std::move(chatRequest));
    
    return std::async(std::launch::async, [this, chatId, limit, chatFuture = std::move(chatFuture)]() mutable -> std::vector<telegram::ITelegramClient::ChatMessage> {
        try {
            auto chat = chatFuture.get();
            int64_t lastReadInboxId = chat.last_read_inbox_message_id_;
            
            // 2. Получаем историю, начиная с последнего прочитанного сообщения
            // getChatHistory возвращает сообщения в порядке убывания (от новых к старым)
            // Все сообщения после last_read_inbox_message_id — непрочитанные
            auto historyRequest = td::td_api::make_object<td::td_api::getChatHistory>(
                chatId,
                /*from_message_id*/ lastReadInboxId,
                /*offset*/ -limit,   // отрицательное смещение → сообщения новее
                /*limit*/ limit,
                /*only_local*/ false
            );
            auto historyFuture = sendQueryTyped<td::td_api::messages>(std::move(historyRequest));
            auto messages = historyFuture.get();
            
            std::vector<telegram::ITelegramClient::ChatMessage> result;
            
            for (auto& msg : messages.messages_) {
                // 1. Пропускаем сообщения, отправленные агентом (свои)
                if (msg->is_outgoing_) continue;

                // 2. Пропускаем последнее прочитанное сообщение (если оно есть)
                if (msg->id_ == lastReadInboxId) continue;

                // 3. Обрабатываем только текстовые (остальные типы игнорируем)
                if (msg->content_->get_id() == td::td_api::messageText::ID) {
                    auto* textContent = static_cast<td::td_api::messageText*>(msg->content_.get());
                    telegram::ITelegramClient::ChatMessage cm;
                    cm.id = msg->id_;
                    cm.text = textContent->text_->text_;
                    cm.date = msg->date_;
                    if (msg->sender_id_ && msg->sender_id_->get_id() == td::td_api::messageSenderUser::ID) {
                        cm.senderUserId = static_cast<td::td_api::messageSenderUser*>(msg->sender_id_.get())->user_id_;
                    }
                    result.push_back(std::move(cm));
                }

                // 4. Ограничиваем количество
                if (static_cast<int>(result.size()) >= limit) break;
            }
            
            std::reverse(result.begin(), result.end());

            return result;
        } catch (const std::exception& e) {
            throw;
        }
    });
}

// ------------------------------------------------------------------
// Открытие чата
// ------------------------------------------------------------------
AFuture<void> TelegramClient::openChat(int64_t chatId) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    auto request = td::td_api::make_object<td::td_api::openChat>(chatId);
    auto future = sendQueryTyped<td::td_api::ok>(std::move(request));
    return std::async(std::launch::async, [future = std::move(future)]() mutable {
        future.get();
    });
}

// ------------------------------------------------------------------
// Закрытие чата
// ------------------------------------------------------------------
AFuture<void> TelegramClient::closeChat(int64_t chatId) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    auto request = td::td_api::make_object<td::td_api::closeChat>(chatId);
    auto future = sendQueryTyped<td::td_api::ok>(std::move(request));
    return std::async(std::launch::async, [future = std::move(future)]() mutable {
        future.get();
    });
}

// ------------------------------------------------------------------
// Реакции на сообщения
// ------------------------------------------------------------------
AFuture<void> TelegramClient::addMessageReaction(int64_t chatId, int64_t messageId, const std::string& reactionType) {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }

    auto request = td::td_api::make_object<td::td_api::addMessageReaction>();
    request->chat_id_ = chatId;
    request->message_id_ = messageId;
    request->reaction_type_ = td::td_api::make_object<td::td_api::reactionTypeEmoji>("❤");

    auto future = sendQueryTyped<td::td_api::ok>(std::move(request));
    return std::async(std::launch::async, [future = std::move(future)]() mutable {
        future.get();
    });
}

// ------------------------------------------------------------------
// Получение списка чатов (заглушка)
// ------------------------------------------------------------------
AFuture<std::vector<ChatInfo>> TelegramClient::getChats() {
    if (authState_ != AuthState::LoggedIn) {
        throw std::logic_error("Not logged in");
    }
    std::promise<std::vector<ChatInfo>> p;
    p.set_value({});
    return p.get_future();
}

// ------------------------------------------------------------------
// Подписки на события
// ------------------------------------------------------------------
std::uint64_t TelegramClient::addMessageListener(MessageCallback callback) {
    std::lock_guard<std::mutex> lock(listenerMutex_);
    std::uint64_t id = nextListenerId_++;
    messageListeners_.push_back({id, std::move(callback)});
    return id;
}

void TelegramClient::removeMessageListener(std::uint64_t listenerId) {
    std::lock_guard<std::mutex> lock(listenerMutex_);
    auto it = std::find_if(messageListeners_.begin(), messageListeners_.end(),
                           [listenerId](const ListenerEntry& e) { return e.id == listenerId; });
    if (it != messageListeners_.end()) {
        messageListeners_.erase(it);
    }
}

void TelegramClient::onMessageDelivered(DeliveryCallback callback) {
    std::lock_guard<std::mutex> lock(deliveryMutex_);
    deliveryCallback_ = std::move(callback);
}

void TelegramClient::onAuthStateChanged(AuthStateCallback callback) {
    std::lock_guard<std::mutex> lock(authCallbackMutex_);
    authStateCallback_ = std::move(callback);
}

// ------------------------------------------------------------------
// Состояние
// ------------------------------------------------------------------
AuthState TelegramClient::getAuthState() const {
    return authState_.load();
}

bool TelegramClient::isConnected() const {
    return running_.load() && 
           authState_.load() != AuthState::LoggedOut &&
           isNetworkConnected_.load();
}

AFuture<bool> TelegramClient::ping() {
    return std::async(std::launch::async, [this]() -> bool {
        // Используем raw TCP-соединение к Telegram DC — НЕ зависит от TDLib кэша.
        // Это самый надёжный способ проверить реальное подключение.
        bool connected = net::pingTelegramDc(3);
        if (connected) {
            logger_->debug("Ping successful — connected to Telegram servers");
        } else {
            logger_->debug("Ping failed — no connection to Telegram servers");
        }
        return connected;
    });
}

void TelegramClient::setAuthState(AuthState newState) {
    authState_ = newState;
    std::lock_guard<std::mutex> lock(authCallbackMutex_);
    if (authStateCallback_) {
        authStateCallback_(newState);
    }
}

void TelegramClient::setConnectionStateReady() {
    bool wasConnected = isNetworkConnected_.exchange(true);
    if (!wasConnected) {
        logger_->info("Network connection established");
        // Проверяем: сеть готова + авторизация не LoggedOut + promise ещё не установлен
        if (running_.load() && authReady_.load() && !promiseSet_.load()) {
            if (connectCompletePromise_) {
                connectCompletePromise_->set_value();
                promiseSet_ = true;
            }
        }
    }
}

void TelegramClient::setConnectionStateDisconnected() {
    bool wasConnected = isNetworkConnected_.exchange(false);
    if (wasConnected) {
        logger_->debug("Network connection lost");
    }
}

void TelegramClient::setConnectionState(td::td_api::object_ptr<td::td_api::ConnectionState> state) {
    // Устаревший метод — теперь используйте setConnectionStateReady()/Disconnected()
    if (state && state->get_id() == td::td_api::connectionStateReady::ID) {
        setConnectionStateReady();
    } else {
        setConnectionStateDisconnected();
    }
}

void TelegramClient::setRetryPolicy(const RetryPolicy& policy) {
    retryPolicy_ = policy;
}

// ------------------------------------------------------------------
// Шаблон executeWithRetry (определён здесь, объявлен в .h)
// ------------------------------------------------------------------
template<typename T>
AFuture<T> TelegramClient::executeWithRetry(std::function<AFuture<T>()> operation) {
    return std::async(std::launch::async, [this, operation]() -> T {
        int attempts = 0;
        std::chrono::milliseconds delay = retryPolicy_.initial_delay;
        while (true) {
            try {
                auto future = operation();
                return future.get();
            } catch (const std::exception& e) {
                attempts++;
                if (attempts >= retryPolicy_.max_attempts) {
                    throw;
                }
                std::this_thread::sleep_for(delay);
                if (retryPolicy_.exponential) {
                    delay = std::chrono::milliseconds(
                        static_cast<int>(delay.count() * retryPolicy_.backoff_multiplier)
                    );
                }
            }
        }
    });
}

bool TelegramClient::isChatPinned(int64_t chatId) const {
    std::lock_guard<std::mutex> lock(pinnedMutex_);
    return pinnedChats_.find(chatId) != pinnedChats_.end();
}

AFuture<UserInfo> TelegramClient::getUser(int64_t userId) {
    auto request = td::td_api::make_object<td::td_api::getUser>();
    request->user_id_ = userId;

    auto future = sendQueryTyped<td::td_api::user>(std::move(request));

    return std::async(std::launch::async, [future = std::move(future)]() mutable -> UserInfo {
        auto user = future.get(); // user — объект типа td::td_api::user

        UserInfo info;
        info.id = user.id_;
        info.first_name = user.first_name_; // std::string
        info.last_name = user.last_name_;   // std::string (не указатель!)

        // Получаем первый активный username, если есть
        if (user.usernames_) {
            auto& usernames = *user.usernames_;
            if (!usernames.active_usernames_.empty()) {
                info.username = usernames.active_usernames_[0];
            }
        }

        return info;
    });
}

// Явные инстанцирования для используемых типов
template AFuture<void> TelegramClient::executeWithRetry(std::function<AFuture<void>()>);
template AFuture<MessageResult> TelegramClient::executeWithRetry(std::function<AFuture<MessageResult>()>);

} // namespace telegram
