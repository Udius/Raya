#pragma once

#include <string>
#include <map>
#include <memory>
#include <functional>

namespace core {

// Абстрактное определение одного инструмента
struct ToolDefinition {
    std::string name;
    std::string description;

    // Пустая функция = нет параметров
    using Handler = std::function<std::string(const std::string& argsJson)>;
    Handler handler;
};

// Абстрактный реестр инструментов — не знает про форматы LLM-провайдеров
class ToolRegistry {
public:
    virtual ~ToolRegistry() = default;

    virtual void registerTool(ToolDefinition def) = 0;
    virtual bool hasTool(const std::string& name) const = 0;

    // Выполнить инструмент — результат и сообщение об ошибке (пусто = успех)
    virtual std::string executeTool(const std::string& name,
                                    const std::string& argsJson,
                                    std::string& errorMessage) const = 0;

    // Получить список зарегистрированных инструментов
    virtual const std::map<std::string, ToolDefinition>& tools() const = 0;
};

} // namespace core
