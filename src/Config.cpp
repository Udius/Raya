#include "config/Config.h"
#include <toml.hpp>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace config {

static toml::value createDefaultConfig() {
    // Создаём таблицу верхнего уровня
    toml::table config;

    // Вкладываем подтаблицы, используя toml::value(toml::table{...})
    config["telegram"] = toml::value(toml::table{
        {"api_id", 0},
        {"api_hash", ""},
        {"database_directory", "./tdlib_session"}
    });

    config["auth"] = toml::value(toml::table{
        {"papik_chat_id", 0},
        {"chat_access_mode", "papik_only"}
    });

    config["llm"] = toml::value(toml::table{
        {"endpoint", "https://polza.ai/api/v1"},
        {"api_key", ""},
        {"model", "google/gemini-2.5-flash-lite"},
        {"max_history_tokens", 8000}
    });

    config["additional_llm"] = toml::value(toml::table{
        {"embedding_endpoint", ""},
        {"embedding_api_key", ""},
        {"embedding_model", ""}
    });

    config["self_model"] = toml::value(toml::table{
        {"update_after_n_responses", 5}
    });

    config["logging"] = toml::value(toml::table{
        {"level", "warn"}
    });
    
    config["output"] = toml::value(toml::table{
        {"level", "deep"}
    });

    config["features"] = toml::value(toml::table{
        {"rebuild_intent_cache", false}
    });

    config["memory"] = toml::value(toml::table{
        {"db_path", "./data/memory.db"},
        {"retrieval", toml::value(toml::table{
            {"enabled", true},
            {"max_results", 5},
            {"max_context_chars", 4000},
            {"alpha", 0.5},
            {"top_k_vector", 30}
        })}
    });

    return toml::value(std::move(config));
}

Config load(const std::string& path) {
    toml::value data;
    std::ifstream file(path);
    if (!file.is_open()) {
        auto defaultData = createDefaultConfig();
        std::ofstream out(path);
        if (!out.is_open()) {
            throw std::runtime_error("Unable to create config file: " + path);
        }
        // Записываем TOML в файл
        out << defaultData;
        std::cout << "[Config] Created default config.toml. Please edit it.\n";
        data = defaultData;
    } else {
        try {
            data = toml::parse(file);
        } catch (const std::exception& e) {
            std::cerr << "[Config] Error parsing config.toml: " << e.what() << "\n";
            throw;
        }
    }

    Config cfg;
    try {
        cfg.additional_llm.embedding_endpoint = toml::find<std::string>(data, "additional_llm", "embedding_endpoint");
        cfg.additional_llm.embedding_api_key = toml::find<std::string>(data, "additional_llm", "embedding_api_key");
        cfg.additional_llm.embedding_model = toml::find<std::string>(data, "additional_llm", "embedding_model");

        cfg.self_model.update_after_n_responses = toml::find<int>(data, "self_model", "update_after_n_responses");

        cfg.telegram.api_id = toml::find<int>(data, "telegram", "api_id");
        cfg.telegram.api_hash = toml::find<std::string>(data, "telegram", "api_hash");
        cfg.telegram.database_directory = toml::find<std::string>(data, "telegram", "database_directory");

        cfg.auth.papik_chat_id = toml::find<int64_t>(data, "auth", "papik_chat_id");
        cfg.auth.chat_access_mode = toml::find<std::string>(data, "auth", "chat_access_mode");

        cfg.logging.level = toml::find<std::string>(data, "logging", "level");
        cfg.output.level = toml::find<std::string>(data, "output", "level");

        cfg.features.rebuild_intent_cache = false;
        if (data.contains("features")) {
            const auto& features = data.at("features");
            if (features.contains("rebuild_intent_cache")) {
                cfg.features.rebuild_intent_cache = toml::get<bool>(features.at("rebuild_intent_cache"));
            }
        }

        // Загрузка LLM
        cfg.llm.endpoint = toml::find<std::string>(data, "llm", "endpoint");
        cfg.llm.api_key = toml::find<std::string>(data, "llm", "api_key");
        cfg.llm.model = toml::find<std::string>(data, "llm", "model");
        cfg.llm.max_history_tokens = toml::find<int>(data, "llm", "max_history_tokens");

        // Загрузка Memory (опциональная секция, есть default)
        cfg.memory.db_path = "./data/memory.db";
        cfg.memory.retrieval.enabled = true;
        cfg.memory.retrieval.max_results = 5;
        cfg.memory.retrieval.max_context_chars = 4000;
        cfg.memory.retrieval.alpha = 0.5;
        cfg.memory.retrieval.top_k_vector = 30;
        if (data.contains("memory")) {
            const auto& mem = data.at("memory");
            if (mem.contains("db_path")) {
                cfg.memory.db_path = toml::get<std::string>(mem.at("db_path"));
            }
            if (mem.contains("retrieval")) {
                const auto& retr = mem.at("retrieval");
                if (retr.contains("enabled")) {
                    cfg.memory.retrieval.enabled =
                        toml::get<bool>(retr.at("enabled"));
                }
                if (retr.contains("max_results")) {
                    cfg.memory.retrieval.max_results =
                        toml::get<int>(retr.at("max_results"));
                }
                if (retr.contains("max_context_chars")) {
                    cfg.memory.retrieval.max_context_chars =
                        toml::get<int>(retr.at("max_context_chars"));
                }
                if (retr.contains("alpha")) {
                    cfg.memory.retrieval.alpha =
                        toml::get<double>(retr.at("alpha"));
                }
                if (retr.contains("top_k_vector")) {
                    cfg.memory.retrieval.top_k_vector =
                        toml::get<int>(retr.at("top_k_vector"));
                }
            }
        }

        // Validate retrieval config.
        if (cfg.memory.retrieval.enabled) {
            if (cfg.memory.retrieval.max_results <= 0) {
                throw std::runtime_error(
                    "Config: memory.retrieval.max_results must be > 0");
            }
            if (cfg.memory.retrieval.max_context_chars <= 0) {
                throw std::runtime_error(
                    "Config: memory.retrieval.max_context_chars must be > 0");
            }
            if (cfg.memory.retrieval.alpha < 0.0 || cfg.memory.retrieval.alpha > 1.0) {
                throw std::runtime_error(
                    "Config: memory.retrieval.alpha must be in [0, 1]");
            }
            if (cfg.memory.retrieval.top_k_vector <= 0) {
                throw std::runtime_error(
                    "Config: memory.retrieval.top_k_vector must be > 0");
            }
        }
    } catch (const std::out_of_range& e) {
        std::cerr << "[Config] Missing required field: " << e.what() << "\n";
        throw;
    }
    return cfg;
}

} // namespace config
