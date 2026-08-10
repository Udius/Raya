#pragma once

#include <string>
#include <chrono>
#include <vector>
#include <ostream>
#include <iostream>

namespace common {

enum class OutputLevel {
    None,   // совсем ничего
    Tools,  // только вызовы инструментов и время мышления
    Main,   // основные события
    Deep    // все, включая внутренние мысли (заглушка)
};

class UserOutput {
public:
    explicit UserOutput(OutputLevel level, std::ostream* output_stream = &std::cout);

    // Основные события
    void onMessageReceived(const std::string& text, int64_t chatId);
    void onThinkingStart();
    void onThinkingDone(double seconds);
    void onThinkingError(const std::string& errorMessage);
    void onToolCall(const std::string& name, const std::string& args);
    void onToolResult(const std::string& result);
    void onReplySent(const std::string& text);

    // Для логирования системного промпта
    void onSystemPrompt(const std::string& prompt);

    // Для deep режима (заглушка)
    void onThought(const std::string& thought);

    // Статический метод для парсинга строки уровня
    static OutputLevel fromString(const std::string& str);
    void onSelfModelUpdated(const std::string& description,
                            const std::vector<std::string>& interests,
                            const std::vector<std::string>& goals);

    // Базовый вывод
    void printGrey(const std::string& text, OutputLevel level);

private:
    OutputLevel level_;
    bool useColors_;
    bool needEmptyLine_ = false;
    std::ostream* output_stream_;

    void printLine(const std::string& line);
    void printWithPrefix(const std::string& prefix, const std::string& text,
                         const std::string& color = "", bool bold = false);
};

} // namespace common