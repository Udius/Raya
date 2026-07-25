#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <chrono>
#include <memory>
#include <functional>
#include <unordered_map>
#include <mutex>
#include <nlohmann/json.hpp>

namespace common {
    class ILogger;
    class UserOutput;
}

namespace core {
    class SelfModelManager;
}

class EmbeddingClient;

namespace core {

// Вспомогательная функция: санитизация невалидных UTF-8 байтов
void sanitize_utf8_standalone(std::string& str);

// ======================== Класс-менеджер (работа с файлами и кэшем) ========================

class WorkingMemory {
public:
    // Конструктор: data_dir — директория для файлов memory_*.json
    explicit WorkingMemory(const std::string& data_dir = "../data/chats",
                           std::shared_ptr<common::ILogger> logger = nullptr);

    // Подключить клиент эмбеддингов для классификации интенций
    void set_embedding_client(std::shared_ptr<EmbeddingClient> client);
    void set_rebuild_intent_cache(bool rebuild);

    // Сохранить память чата на диск
    void save_memory(int64_t chatId);

    // Сохранить ВСЕ загруженные памяти
    void save_all();

    // Явно загрузить память чата
    void load_memory(int64_t chatId);

    // Путь к файлу памяти
    std::string file_path(int64_t chatId) const;

    // Обновить память чата из JSON-блока <state> (ответ LLM)
    void update_from_state(int64_t chatId, const nlohmann::json& state);

    // Санитизация невалидных UTF-8 байтов
    void sanitize_utf8(std::string& str) const;

    // Извлечь блок <state>...</state> из ответа LLM (статический)
    static bool extract_state_block(const std::string& response,
                                    std::string& state_json,
                                    std::string& clean_answer);

    // Компилировать состояние памяти в полный системный промпт
    std::string compile_memory_to_instructions(int64_t chatId,
                                                const std::string& systemPrompt,
                                                const std::shared_ptr<SelfModelManager>& selfModel,
                                                std::shared_ptr<common::UserOutput> userOutput,
                                                std::shared_ptr<common::ILogger> logger) const;

    // === ЕДИНЫЕ МЕТОДЫ ОБНОВЛЕНИЯ ===

    // Обновление рабочей памяти при получении сообщения от пользователя.
    // Принимает пользовательский текст и (опционально) результат классификации интенции.
    // Сам вычисляет: utterance_style, sarcasm_risk, cognitive_load, time_delta_history.
    void update_on_user_message(int64_t chatId,
                                 const std::string& userText,
                                 const std::string& intent = "");

    // Обновление рабочей памяти после ответа агента.
    // Принимает текст ответа и текст пользователя.
    // Сам вычисляет: self_confidence, dialogue_temperature, pending_communicative_act,
    //               mirror_degree, repetition_guard, ongoing_commitments.
    void update_on_agent_response(int64_t chatId,
                                   const std::string& responseText,
                                   const std::string& userText);

    // Установка владения очередью (после ответа)
    void set_turn_ownership_agent(int64_t chatId);

private:
    // ======================== Состояние памяти чата (приватный тип) ========================

    struct State {
        // --- Внимательный прожектор ---
        struct {
            std::string current_topic = "";
            std::vector<std::string> referential_chain; // до 3 элементов
        } attentional_spotlight;

        // --- Приписанные намерения ---
        struct {
            std::string user_immediate_goal = ""; // "жалоба", "совет", "самоутверждение", "проверка", "эмоциональная_разрядка", "рутина"
            float cognitive_load = 0.0f;          // 0.0 – 1.0
        } attributed_intent;

        // --- План ближайших действий ---
        struct {
            std::string pending_communicative_act = ""; // "уточнить", "поддержать", "переспросить", "сменить_тему", "задать_вопрос"
            std::string draft_emotional_color = "нейтрально"; // "нейтрально", "тепло", "иронично", "серьёзно", "саркастично"
        } next_action_plan;

        // --- Тональная гомеостаз ---
        struct {
            float dialogue_temperature = 0.0f;   // -1.0 … +1.0
            bool sarcasm_risk_flag = false;
        } tonal_homeostasis;

        // --- Взятые обязательства ---
        struct {
            std::vector<std::string> pending_promises; // до 2 элементов
            bool pending = false;
        } ongoing_commitments;

        // --- Проксимальные триггеры ---
        struct {
            std::string last_user_utterance_style = ""; // "короткое", "развёрнутое", "эмоциональное", "формальное", "саркастичное", "вопросительное"
        } proximal_triggers;

        // --- Эпизодический проблеск ---
        std::string episodic_glimpse = ""; // мысленный образ

        // --- Владение очередью ---
        std::string turn_ownership = "user"; // "user" или "agent"

        // --- Срочность ответа ---
        float response_urgency = 0.0f; // 0.0 – 1.0

        // --- Оценка уверенности в себе ---
        float self_confidence_estimate = 0.0f; // 0.0 – 1.0

        // --- Защита от повторов ---
        std::vector<std::string> repetition_guard; // 2 последних уникальных слова

        // --- История временных дельт (последние 5 пауз в минутах) ---
        mutable std::vector<float> time_delta_history;

        // --- Степень зеркалирования ---
        float mirror_degree = 0.0f; // 0.0 – 1.0

        // --- Время последнего сообщения (только в памяти, не сериализуется) ---
        mutable std::chrono::system_clock::time_point last_message_time;

        // Утилита: сброс к дефолту
        void reset() {
            attentional_spotlight.current_topic = "";
            attentional_spotlight.referential_chain.clear();
            attributed_intent.user_immediate_goal = "";
            attributed_intent.cognitive_load = 0.0f;
            next_action_plan.pending_communicative_act = "";
            next_action_plan.draft_emotional_color = "нейтрально";
            tonal_homeostasis.dialogue_temperature = 0.0f;
            tonal_homeostasis.sarcasm_risk_flag = false;
            ongoing_commitments.pending_promises.clear();
            ongoing_commitments.pending = false;
            proximal_triggers.last_user_utterance_style = "";
            episodic_glimpse = "";
            turn_ownership = "user";
            response_urgency = 0.0f;
            self_confidence_estimate = 0.0f;
            repetition_guard.clear();
            time_delta_history.clear();
            mirror_degree = 0.0f;
            last_message_time = std::chrono::system_clock::time_point::min();
        }
    };

    // ======================== Внутренние методы (CRUD) ========================

    void save_memory_internal(int64_t chatId, const State& mem) const;
    void load_memory_internal(int64_t chatId, State& mem) const;
    float compute_delta(State& mem);

    // ======================== Эвристики (вычисление полей) ========================

    // Определение стиля высказывания пользователя
    std::string determine_user_utterance_style(const std::string& text) const;

    // Обнаружение сарказма
    bool detect_sarcasm(const std::string& text) const;

    // Оценка когнитивной нагрузки
    float estimate_cognitive_load(const std::string& text) const;

    // Оценка уверенности агента
    float estimate_self_confidence(const std::string& text) const;

    // Обновление тонального гомеостаза
    float estimate_dialogue_temperature(const std::string& text, float currentTemp) const;

    // Оценка коммуникативного акта
    std::string estimate_pending_communicative_act(const std::string& text) const;

    // Степень зеркалирования
    float estimate_mirror_degree(const std::string& userText, const std::string& responseText) const;

    // Значимые слова для защиты от повторов
    std::vector<std::string> extract_significant_words(const std::string& text) const;

    // Обновление обязательств на основе ответа
    void update_commitments_on_reply(std::vector<std::string>& promises,
                                      bool& pending,
                                      const std::string& responseText) const;

    // Классификация интенции (с использованием embeddingClient_)
    std::string classify_intent(const std::string& text);
    void load_intent_examples();
    void load_default_intents();
    std::string compute_sha256(const std::string& data) const;
    bool load_intent_cache();
    bool save_intent_cache();
    double cosine_similarity(const std::vector<float>& a, const std::vector<float>& b);

    // ======================== Компиляция ========================

    std::string compile_memory_instructions(const State& mem) const;

    // ======================== Поля ========================

    std::string data_dir_;
    std::unordered_map<int64_t, State> memories_;
    mutable std::mutex mutex_;
    std::shared_ptr<common::ILogger> logger_;

    // Зависимости
    std::shared_ptr<EmbeddingClient> embeddingClient_;
    std::unordered_map<std::string, std::vector<float>> intentEmbeddings_;
    double intentThreshold_ = 0.7;
    bool rebuildIntentCache_ = false;
};

} // namespace core
