#pragma once

#include <string>
#include <cstdint>

namespace config {

struct TelegramConfig {
    int api_id;
    std::string api_hash;
    std::string database_directory;
};

struct AuthConfig {
    int64_t papik_chat_id;
    std::string chat_access_mode;   // "papik_only", "pinned_only", "all"
};

struct LoggingConfig {
    std::string level;
};

struct LlmConfig {
    std::string endpoint;
    std::string api_key;
    std::string model;
    int max_history_tokens = 8000;
};

struct OutputConfig {
    std::string level; // none, tools, main, deep
};

struct AdditionalLlmConfig {
    std::string embedding_endpoint;
    std::string embedding_api_key;
    std::string embedding_model;
};

struct SelfModelConfig {
    int update_after_n_responses = 5;
};

struct FeaturesConfig {
    bool rebuild_intent_cache = false;
};

struct MemoryConfig {
    // Путь к файлу SQLite-базы Memory. Директория создаётся автоматически.
    std::string db_path = "./data/memory.db";

    // Настройки read-only retrieval.
    struct RetrievalConfig {
        bool enabled = true;
        int max_results = 5;
        int max_context_chars = 4000;
        double alpha = 0.5;           // Weight for lexical score (1-alpha for semantic)
        int top_k_vector = 30;         // Number of semantic candidates to consider
    };
    RetrievalConfig retrieval;
};

struct Config {
    TelegramConfig telegram;
    AuthConfig auth;
    LoggingConfig logging;
    LlmConfig llm;
    AdditionalLlmConfig additional_llm;
    SelfModelConfig self_model;
    OutputConfig output;
    FeaturesConfig features;
    MemoryConfig memory;
};

/// Загружает конфигурацию из файла config.toml.
/// Если файл не существует, создаёт его с дефолтными значениями.
Config load(const std::string& path = "../config.toml");

} // namespace config