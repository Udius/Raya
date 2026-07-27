#include "core/ToolRegistry.h"
#include "IOpenAIChat.h"
#include <nlohmann/json.hpp>

namespace core {

void ToolRegistry::registerTool(ToolDefinition def) {
    tools_[def.name] = std::move(def);
}

bool ToolRegistry::hasTool(const std::string& name) const {
    return tools_.find(name) != tools_.end();
}

std::string ToolRegistry::executeTool(const std::string& name,
                                       const std::string& argsJson,
                                       std::string& errorMessage) const {
    auto it = tools_.find(name);
    if (it == tools_.end()) {
        errorMessage = "Unknown tool: " + name;
        return "";
    }
    try {
        nlohmann::json args = nlohmann::json::parse(argsJson);
        return it->second.handler(args.dump());
    } catch (const nlohmann::json::exception& e) {
        errorMessage = "Invalid JSON arguments for tool " + name + ": " + e.what();
        return "";
    } catch (const std::exception& e) {
        errorMessage = e.what();
        return "";
    } catch (...) {
        errorMessage = "Unknown error in tool " + name;
        return "";
    }
}

std::vector<IOpenAIChat::Tool> ToolRegistry::getLLMTools() const {
    std::vector<IOpenAIChat::Tool> result;
    result.reserve(tools_.size());
    for (const auto& [name, def] : tools_) {
        IOpenAIChat::Tool tool;
        tool.type = "function";
        tool.function.name = def.name;
        tool.function.description = def.description;
        if (!def.parametersJson.empty()) {
            tool.function.parameters = nlohmann::json::parse(def.parametersJson);
        } else {
            tool.function.parameters = nlohmann::json::object();
        }
        result.push_back(std::move(tool));
    }
    return result;
}

} // namespace core