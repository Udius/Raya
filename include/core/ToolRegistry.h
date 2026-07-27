#pragma once

#include <string>
#include <map>
#include <functional>
#include <vector>
#include "IOpenAIChat.h"

namespace core {

// Определение одного инструмента
struct ToolDefinition {
    std::string name;
    std::string description;
    // JSON-схема параметров (JSON Schema), пустая = нет параметров
    std::string parametersJson;
    // Хендлер: принимает сырой JSON-строкой, парсинг внутри ToolRegistry
    using Handler = std::function<std::string(const std::string& argsJson)>;
    Handler handler;
};

// Реестр инструментов
class ToolRegistry {
public:
    void registerTool(ToolDefinition def);
    bool hasTool(const std::string& name) const;

    // Выполнить инструмент — результат и сообщение об ошибке (пусто = успех)
    std::string executeTool(const std::string& name,
                            const std::string& argsJson,
                            std::string& errorMessage) const;

    // Получить список инструментов в формате, понятном LLM-провайдеру
    std::vector<IOpenAIChat::Tool> getLLMTools() const;

private:
    std::map<std::string, ToolDefinition> tools_;
};

} // namespace core
