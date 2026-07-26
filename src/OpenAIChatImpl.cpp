// src/OpenAIChatImpl.cpp
#include "OpenAIChatImpl.h"
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <sstream>
#include <iostream>
#include <chrono>

using json = nlohmann::json;

// Санитизация UTF-8: заменяет невалидные байты на '?'
static void sanitizeUtf8(std::string& str) {
    std::string result;
    result.reserve(str.size());
    for (size_t i = 0; i < str.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(str[i]);

        if ((c & 0x80) == 0x00) {
            result += str[i];
        } else if ((c & 0xE0) == 0xC0) {
            if (i + 1 < str.size() && (static_cast<unsigned char>(str[i + 1]) & 0xC0) == 0x80) {
                result += str[i]; result += str[i + 1]; i++;
            } else result += '?';
        } else if ((c & 0xF0) == 0xE0) {
            if (i + 2 < str.size() &&
                (static_cast<unsigned char>(str[i + 1]) & 0xC0) == 0x80 &&
                (static_cast<unsigned char>(str[i + 2]) & 0xC0) == 0x80) {
                result += str[i]; result += str[i + 1]; result += str[i + 2]; i += 2;
            } else result += '?';
        } else if ((c & 0xF8) == 0xF0) {
            if (i + 3 < str.size() &&
                (static_cast<unsigned char>(str[i + 1]) & 0xC0) == 0x80 &&
                (static_cast<unsigned char>(str[i + 2]) & 0xC0) == 0x80 &&
                (static_cast<unsigned char>(str[i + 3]) & 0xC0) == 0x80) {
                result += str[i]; result += str[i + 1]; result += str[i + 2]; result += str[i + 3]; i += 3;
            } else result += '?';
        } else {
            result += '?';
        }
    }
    str = std::move(result);
}

// Callback для записи ответа
static size_t WriteCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t totalSize = size * nmemb;
    std::string* response = static_cast<std::string*>(userp);
    response->append(static_cast<char*>(contents), totalSize);
    return totalSize;
}

OpenAIChatImpl::OpenAIChatImpl(const Endpoint& endpoint, const std::string& model, std::shared_ptr<common::ILogger> logger)
    : endpoint_(endpoint), model_(model), logger_(std::move(logger)) {}
    
OpenAIChatImpl::ChatResponse OpenAIChatImpl::chat(const Session& session, const std::vector<Tool>& tools) {
    using json = nlohmann::json;
    logger_->debug("OpenAIChatImpl::chat() called");
    logger_->debug("OpenAIChatImpl: system prompt size=" + std::to_string(session.systemPrompt.size()) +
                   " messages=" + std::to_string(session.messages.size()));

    json requestBody;
    requestBody["model"] = model_;
    requestBody["messages"] = json::array();

    // Добавляем системный промпт (санитизируем UTF-8)
    std::string sanitizedPrompt = session.systemPrompt;
    sanitizeUtf8(sanitizedPrompt);
    logger_->debug("OpenAIChatImpl: sanitized system prompt size=" + std::to_string(sanitizedPrompt.size()));

    if (!sanitizedPrompt.empty()) {
        json systemMsg;
        systemMsg["role"] = "system";
        systemMsg["content"] = sanitizedPrompt;
        requestBody["messages"].push_back(systemMsg);
    }

    // Добавляем историю (включая сообщения с ролью Tool)
    for (const auto& msg : session.messages) {
        json msgJson;
        std::string roleStr;
        switch (msg.role) {
            case Role::System: roleStr = "system"; break;
            case Role::User: roleStr = "user"; break;
            case Role::Assistant: roleStr = "assistant"; break;
            case Role::Tool: roleStr = "tool"; break;
            default: continue;
        }
        msgJson["role"] = roleStr;
        // Санитизируем каждый контент сообщения
        std::string sanitizedContent = msg.content;
        sanitizeUtf8(sanitizedContent);
        msgJson["content"] = sanitizedContent;

        // Assistant с tool_calls — отправляем массив tool_calls
        if (msg.role == Role::Assistant && !msg.tool_calls.empty()) {
            json toolCallsArray = json::array();
            for (const auto& tc : msg.tool_calls) {
                json tcJson;
                tcJson["id"] = tc.id;
                tcJson["type"] = tc.type;
                json func;
                func["name"] = tc.function_name;
                func["arguments"] = tc.arguments.is_string() ? tc.arguments.get<std::string>() : tc.arguments.dump();
                tcJson["function"] = func;
                toolCallsArray.push_back(tcJson);
            }
            msgJson["tool_calls"] = toolCallsArray;
        }

        // Tool сообщение — обязательно tool_call_id
        if (msg.role == Role::Tool && !msg.tool_call_id.empty()) {
            msgJson["tool_call_id"] = msg.tool_call_id;
        }
        requestBody["messages"].push_back(msgJson);
    }

    // Добавляем инструменты, если есть
    if (!tools.empty()) {
        json toolsArray = json::array();
        for (const auto& tool : tools) {
            json toolJson;
            toolJson["type"] = "function";
            toolJson["function"]["name"] = tool.function.name;
            toolJson["function"]["description"] = tool.function.description;
            toolJson["function"]["parameters"] = tool.function.parameters;
            toolsArray.push_back(toolJson);
        }
        requestBody["tools"] = toolsArray;
    }

    requestBody["temperature"] = 0.7;
    requestBody["max_tokens"] = 4000;

    std::string body = requestBody.dump();

    // URL для запроса
    std::string url = endpoint_.baseUrl + "/chat/completions";

    // Инициализация curl
    CURL* curl = curl_easy_init();
    if (!curl) {
        throw std::runtime_error("Failed to initialize curl");
    }

    std::string responseString;
    std::string authHeader = "Authorization: Bearer " + endpoint_.bearerKey;

    // Настройки
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, body.size());

    // Заголовки
    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");
    headers = curl_slist_append(headers, authHeader.c_str());
    headers = curl_slist_append(headers, "User-Agent: Raya-AI-Agent/1.0");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

    // Таймауты
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);

    // SSL (проверка сертификата включена по умолчанию)
    // Можно отключить для теста: curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);

    // Callback для записи ответа
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &responseString);

    // Выполнение запроса
    logger_->debug("Sending request to URL: " + url);
    CURLcode res = curl_easy_perform(curl);
    logger_->debug("curl_easy_perform finished with code " + std::to_string(res));

    // Обработка ошибок
    if (res != CURLE_OK) {
        std::string errorMsg = "curl error: " + std::string(curl_easy_strerror(res));
        std::cerr << "[OpenAIChat] " << errorMsg << std::endl;
        curl_easy_cleanup(curl);
        curl_slist_free_all(headers);
        throw std::runtime_error(errorMsg);
    }

    // Получение HTTP-кода
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);

    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);

    // Проверка статуса
    if (http_code != 200) {
        std::string errorMsg = "API returned status " + std::to_string(http_code) +
                               ": " + responseString;
        std::cerr << "[OpenAIChat] " << errorMsg << std::endl;
        throw std::runtime_error(errorMsg);
    }

    // Парсинг ответа
    try {
        json response = json::parse(responseString);
        auto choices = response["choices"];
        if (choices.empty()) {
            throw std::runtime_error("No choices in response");
        }

        auto message = choices[0]["message"];
        ChatResponse result;

        // Проверяем наличие tool_calls
        if (message.contains("tool_calls") && !message["tool_calls"].empty()) {
            logger_->debug("LLM returned " + std::to_string(message["tool_calls"].size()) + " tool_calls");
            for (const auto& tc : message["tool_calls"]) {
                ToolCall call;
                call.id = tc["id"].get<std::string>();
                call.type = tc["type"].get<std::string>();
                call.function_name = tc["function"]["name"].get<std::string>();

                // arguments может быть строкой или объектом
                if (tc["function"]["arguments"].is_string()) {
                    call.arguments = json::parse(tc["function"]["arguments"].get<std::string>());
                } else {
                    call.arguments = tc["function"]["arguments"];
                }
                result.tool_calls.push_back(call);
            }
            logger_->debug("Tool calls parsed: " + std::to_string(result.tool_calls.size()));
        } else if (message.contains("content") && message["content"].is_string()) {
            result.content = message["content"].get<std::string>();
            logger_->debug("LLM returned text content, size=" + std::to_string(result.content.size()));
        } else {
            logger_->error("Unexpected response format: no tool_calls and no content");
            throw std::runtime_error("Unexpected response format");
        }

        return result;
    } catch (const std::exception& e) {
        std::cerr << "[OpenAIChat] Parse error: " << e.what() << std::endl;
        throw std::runtime_error("Failed to parse response: " + std::string(e.what()));
    }
}