#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <chrono>
#include <memory>
#include <unordered_map>
#include <mutex>
#include <nlohmann/json.hpp>

namespace common {
    class ILogger;
}

namespace core {

// Вспомогательная функция: санитизация невалидных UTF-8 байтов
void sanitize_utf8_standalone(std::string& str);

// ======================== Структура данных (состояние памяти чата) ========================

struct WorkingMemoryState {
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

    // --- Проксимальная временная дельта ---
    float proximal_time_delta = 0.0f; // секунды с последней реплики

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
        proximal_time_delta = 0.0f;
        mirror_degree = 0.0f;
        last_message_time = std::chrono::system_clock::time_point::min();
    }
};

// ======================== Класс-менеджер (работа с файлами и кэшем) ========================

class WorkingMemory {
public:
    // Конструктор: data_dir — директория для файлов memory_*.json
    explicit WorkingMemory(const std::string& data_dir = "../data/chats",
                           std::shared_ptr<common::ILogger> logger = nullptr);

    // Получить память чата (загружает из файла при первом обращении)
    WorkingMemoryState& get_memory(int64_t chatId);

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

    // Вычислить временную дельту с последнего сообщения
    float compute_proximal_time_delta(int64_t chatId, WorkingMemoryState& mem);

    // Санитизация невалидных UTF-8 байтов
    void sanitize_utf8(std::string& str) const;

    // Извлечь блок <state>...</state> из ответа LLM (статический)
    static bool extract_state_block(const std::string& response,
                                    std::string& state_json,
                                    std::string& clean_answer);

    // Компилировать состояние памяти в текстовые инструкции для системного промпта
    std::string compile_memory_to_instructions(const WorkingMemoryState& mem) const;

private:
    // Внутренние методы (без блокировки — вызываются уже внутри lock)
    void save_memory_internal(int64_t chatId, const WorkingMemoryState& mem) const;
    void load_memory_internal(int64_t chatId, WorkingMemoryState& mem) const;

    std::string data_dir_;
    std::unordered_map<int64_t, WorkingMemoryState> memories_;
    mutable std::mutex mutex_;
    std::shared_ptr<common::ILogger> logger_;
};

} // namespace core
