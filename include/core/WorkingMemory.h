#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <chrono>

namespace core {

struct WorkingMemory {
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

} // namespace core
