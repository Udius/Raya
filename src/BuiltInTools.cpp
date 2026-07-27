#include "core/ToolRegistry.h"
#include <nlohmann/json.hpp>
#include <chrono>
#include <ctime>
#include <sstream>
#include <iomanip>

using json = nlohmann::json;

namespace core::builtins {

// Заполняет registry встроенными инструментами
void registerBuiltins(ToolRegistry& registry) {
    // --- get_current_time ---
    ToolDefinition timeTool;
    timeTool.name = "get_current_time";
    timeTool.description = "Get the current date and time in format YYYY-MM-DD HH:MM:SS";
    timeTool.handler = [](const std::string&) -> std::string {
        auto now = std::chrono::system_clock::now();
        std::time_t t = std::chrono::system_clock::to_time_t(now);
        std::tm tm = *std::localtime(&t);
        std::ostringstream oss;
        oss << std::put_time(&tm, "%Y-%m-%d %H:%M:%S");
        return oss.str();
    };
    registry.registerTool(std::move(timeTool));

    // --- update_state ---
    // LLM вызывает этот инструмент для обновления внутреннего состояния.
    // Аргументы: JSON-объект с полями:
    //   current_topic — тема текущего разговора
    //   episodic_glimpse — краткий эпизодический момент
    //   pending_promises — массив обещаний (до 2)
    //   pending — boolean, есть ли активные обязательства
    //   draft_emotional_color — тон ответа: "тепло", "ирония", "сочувствие", "нейтрально", "поддержка", "юмор"
    ToolDefinition stateTool;
    stateTool.name = "update_state";
    stateTool.description = "Update the agent's internal state after processing a message. Pass the current context as JSON.";
    stateTool.parametersJson = R"({"type":"object","properties":{"current_topic":{"type":"string"},"episodic_glimpse":{"type":"string"},"pending_promises":{"type":"array","items":{"type":"string"}},"pending":{"type":"boolean"},"draft_emotional_color":{"type":"string","enum":["тепло","ирония","сочувствие","нейтрально","поддержка","юмор"]}},"required":[]})";
    stateTool.handler = [](const std::string&) -> std::string {
        return "ok";
    };
    registry.registerTool(std::move(stateTool));
}

} // namespace core::builtins
