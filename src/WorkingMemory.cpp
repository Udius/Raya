// src/WorkingMemory.cpp
#include "core/WorkingMemory.h"
#include "common/ILogger.h"
#include <fstream>
#include <filesystem>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <openssl/sha.h>
#include <openssl/evp.h>

namespace core {

// ======================== Standalone: санитизация UTF-8 ========================

void sanitize_utf8_standalone(std::string& str) {
    std::string result;
    result.reserve(str.size());

    for (size_t i = 0; i < str.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(str[i]);

        if ((c & 0x80) == 0x00) {
            result += str[i];
        } else if ((c & 0xE0) == 0xC0) {
            if (i + 1 < str.size() && (static_cast<unsigned char>(str[i + 1]) & 0xC0) == 0x80) {
                result += str[i]; result += str[i + 1]; i++;
            } else result += '?';
        } else if ((c & 0xF0) == 0xE0) {
            if (i + 2 < str.size() &&
                (static_cast<unsigned char>(str[i + 1]) & 0xC0) == 0x80 &&
                (static_cast<unsigned char>(str[i + 2]) & 0xC0) == 0x80) {
                result += str[i]; result += str[i + 1]; result += str[i + 2]; i += 2;
            } else result += '?';
        } else if ((c & 0xF8) == 0xF0) {
            if (i + 3 < str.size() &&
                (static_cast<unsigned char>(str[i + 1]) & 0xC0) == 0x80 &&
                (static_cast<unsigned char>(str[i + 2]) & 0xC0) == 0x80 &&
                (static_cast<unsigned char>(str[i + 3]) & 0xC0) == 0x80) {
                result += str[i]; result += str[i + 1]; result += str[i + 2]; result += str[i + 3]; i += 3;
            } else result += '?';
        } else {
            result += '?';
        }
    }
    str = std::move(result);
}

// ======================== Конструктор / Деструктор ========================

WorkingMemory::WorkingMemory(const std::string& data_dir,
                             std::shared_ptr<common::ILogger> logger)
    : data_dir_(data_dir)
    , logger_(std::move(logger)) {
    std::filesystem::create_directories(data_dir_);
}

// ======================== Базовые CRUD-методы ========================

WorkingMemoryState& WorkingMemory::get_memory(int64_t chatId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = memories_.find(chatId);
    if (it != memories_.end()) {
        return it->second;
    }

    // Чата нет в кэше — загружаем из файла
    load_memory_internal(chatId, memories_[chatId]);
    return memories_[chatId];
}

void WorkingMemory::save_memory(int64_t chatId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = memories_.find(chatId);
    if (it == memories_.end()) {
        if (logger_) logger_->warn("WorkingMemory::save_memory: chat " + std::to_string(chatId) + " not found in cache");
        return;
    }
    save_memory_internal(chatId, it->second);
}

void WorkingMemory::save_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [chatId, mem] : memories_) {
        save_memory_internal(chatId, mem);
    }
}

void WorkingMemory::load_memory(int64_t chatId) {
    std::lock_guard<std::mutex> lock(mutex_);
    load_memory_internal(chatId, memories_[chatId]);
}

std::string WorkingMemory::file_path(int64_t chatId) const {
    return data_dir_ + "/memory_" + std::to_string(chatId) + ".json";
}

// ======================== Сериализация / Десериализация ========================

void WorkingMemory::save_memory_internal(int64_t chatId, const WorkingMemoryState& mem) const {
    using json = nlohmann::json;

    auto sanitize = [this](std::string s) {
        sanitize_utf8(s);
        return s;
    };

    json j;
    j["attentional_spotlight"] = {
        {"current_topic", sanitize(mem.attentional_spotlight.current_topic)},
        {"referential_chain", mem.attentional_spotlight.referential_chain}
    };
    j["attributed_intent"] = {
        {"user_immediate_goal", sanitize(mem.attributed_intent.user_immediate_goal)},
        {"cognitive_load", mem.attributed_intent.cognitive_load}
    };
    j["next_action_plan"] = {
        {"pending_communicative_act", sanitize(mem.next_action_plan.pending_communicative_act)},
        {"draft_emotional_color", sanitize(mem.next_action_plan.draft_emotional_color)}
    };
    j["tonal_homeostasis"] = {
        {"dialogue_temperature", mem.tonal_homeostasis.dialogue_temperature},
        {"sarcasm_risk_flag", mem.tonal_homeostasis.sarcasm_risk_flag}
    };

    std::vector<std::string> cleanPromises;
    for (const auto& p : mem.ongoing_commitments.pending_promises) {
        cleanPromises.push_back(sanitize(p));
    }
    j["ongoing_commitments"] = {
        {"pending_promises", cleanPromises},
        {"pending", mem.ongoing_commitments.pending}
    };
    j["proximal_triggers"] = {
        {"last_user_utterance_style", sanitize(mem.proximal_triggers.last_user_utterance_style)}
    };
    j["episodic_glimpse"] = sanitize(mem.episodic_glimpse);
    j["turn_ownership"] = sanitize(mem.turn_ownership);
    j["response_urgency"] = mem.response_urgency;
    j["self_confidence_estimate"] = mem.self_confidence_estimate;

    std::vector<std::string> cleanRepGuard;
    for (const auto& w : mem.repetition_guard) {
        cleanRepGuard.push_back(sanitize(w));
    }
    j["repetition_guard"] = cleanRepGuard;
    j["proximal_time_delta"] = mem.proximal_time_delta;
    j["mirror_degree"] = mem.mirror_degree;

    std::string filePath = file_path(chatId);
    std::filesystem::create_directories(data_dir_);
    std::ofstream file(filePath);
    if (!file.is_open()) {
        if (logger_) logger_->warn("WorkingMemory: Could not open file for writing: " + filePath);
        return;
    }

    try {
        file << j.dump(2);
        if (logger_) logger_->debug("Working memory for chat " + std::to_string(chatId) + " saved to " + filePath);
    } catch (const std::exception& e) {
        if (logger_) logger_->error("WorkingMemory: Failed to dump JSON for chat " + std::to_string(chatId) + ": " + std::string(e.what()));
    }
}

void WorkingMemory::load_memory_internal(int64_t chatId, WorkingMemoryState& mem) const {
    using json = nlohmann::json;

    // Гарантируем, что запись создана (пустая с дефолтными значениями)
    mem.reset();

    std::string filePath = file_path(chatId);
    std::ifstream file(filePath);
    if (!file.is_open()) {
        if (logger_) logger_->debug("WorkingMemory: File not found for chat " + std::to_string(chatId) + ", using defaults.");
        return;
    }

    if (file.peek() == std::ifstream::traits_type::eof()) {
        if (logger_) logger_->debug("WorkingMemory: File is empty for chat " + std::to_string(chatId) + ", using defaults.");
        return;
    }

    try {
        json j;
        file >> j;

        if (j.contains("attentional_spotlight")) {
            mem.attentional_spotlight.current_topic = j["attentional_spotlight"].value("current_topic", "");
            mem.attentional_spotlight.referential_chain =
                j["attentional_spotlight"].value("referential_chain", std::vector<std::string>{});
        }
        if (j.contains("attributed_intent")) {
            mem.attributed_intent.user_immediate_goal = j["attributed_intent"].value("user_immediate_goal", "");
            mem.attributed_intent.cognitive_load = j["attributed_intent"].value("cognitive_load", 0.0f);
        }
        if (j.contains("next_action_plan")) {
            mem.next_action_plan.pending_communicative_act =
                j["next_action_plan"].value("pending_communicative_act", "");
            mem.next_action_plan.draft_emotional_color =
                j["next_action_plan"].value("draft_emotional_color", "нейтрально");
        }
        if (j.contains("tonal_homeostasis")) {
            mem.tonal_homeostasis.dialogue_temperature =
                j["tonal_homeostasis"].value("dialogue_temperature", 0.0f);
            mem.tonal_homeostasis.sarcasm_risk_flag =
                j["tonal_homeostasis"].value("sarcasm_risk_flag", false);
        }
        if (j.contains("ongoing_commitments")) {
            mem.ongoing_commitments.pending_promises =
                j["ongoing_commitments"].value("pending_promises", std::vector<std::string>{});
            mem.ongoing_commitments.pending =
                j["ongoing_commitments"].value("pending", false);
        }
        if (j.contains("proximal_triggers")) {
            mem.proximal_triggers.last_user_utterance_style =
                j["proximal_triggers"].value("last_user_utterance_style", "");
        }
        mem.episodic_glimpse = j.value("episodic_glimpse", "");
        mem.turn_ownership = j.value("turn_ownership", "user");
        mem.response_urgency = j.value("response_urgency", 0.0f);
        mem.self_confidence_estimate = j.value("self_confidence_estimate", 0.0f);
        mem.repetition_guard = j.value("repetition_guard", std::vector<std::string>{});
        mem.proximal_time_delta = j.value("proximal_time_delta", 0.0f);
        mem.mirror_degree = j.value("mirror_degree", 0.0f);

        if (logger_) logger_->info("Working memory loaded for chat " + std::to_string(chatId) + " from " + filePath);
    } catch (const std::exception& e) {
        if (logger_) logger_->error("WorkingMemory: Failed to parse memory for chat " + std::to_string(chatId) + ": " + std::string(e.what()) + ". Using defaults.");
    }
}

// ======================== Обновление из JSON (из <state> блока LLM) ========================

void WorkingMemory::update_from_state(int64_t chatId, const nlohmann::json& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto& mem = memories_[chatId];

    if (state.contains("current_topic") && state["current_topic"].is_string()) {
        mem.attentional_spotlight.current_topic = state["current_topic"].get<std::string>();
    } else {
        mem.attentional_spotlight.current_topic = "";
    }

    if (state.contains("episodic_glimpse") && state["episodic_glimpse"].is_string()) {
        mem.episodic_glimpse = state["episodic_glimpse"].get<std::string>();
    } else {
        mem.episodic_glimpse = "";
    }

    if (state.contains("pending_promises") && state["pending_promises"].is_array()) {
        mem.ongoing_commitments.pending_promises.clear();
        for (const auto& p : state["pending_promises"]) {
            if (p.is_string() && mem.ongoing_commitments.pending_promises.size() < 2) {
                mem.ongoing_commitments.pending_promises.push_back(p.get<std::string>());
            }
        }
    } else {
        mem.ongoing_commitments.pending_promises.clear();
    }

    if (state.contains("pending") && state["pending"].is_boolean()) {
        mem.ongoing_commitments.pending = state["pending"].get<bool>();
    } else {
        mem.ongoing_commitments.pending = false;
    }

    if (state.contains("draft_emotional_color") && state["draft_emotional_color"].is_string()) {
        std::string color = state["draft_emotional_color"].get<std::string>();
        static const std::vector<std::string> validColors = {
            "тепло", "ирония", "сочувствие", "нейтрально", "поддержка", "юмор"
        };
        if (std::find(validColors.begin(), validColors.end(), color) != validColors.end()) {
            mem.next_action_plan.draft_emotional_color = color;
        } else {
            if (logger_) logger_->warn("WorkingMemory: Unknown draft_emotional_color: '" + color + "', using default");
            mem.next_action_plan.draft_emotional_color = "нейтрально";
        }
    } else {
        mem.next_action_plan.draft_emotional_color = "нейтрально";
    }

    if (logger_) {
        logger_->debug("[WorkingMemory::update_from_state] chat " + std::to_string(chatId) +
                       " current_topic='" + mem.attentional_spotlight.current_topic + "'" +
                       " episodic_glimpse='" + mem.episodic_glimpse + "'" +
                       " pending_promises=" + std::to_string(mem.ongoing_commitments.pending_promises.size()) +
                       " pending=" + std::to_string(mem.ongoing_commitments.pending) +
                       " draft_emotional_color='" + mem.next_action_plan.draft_emotional_color + "'");
    }
}

// ======================== Вспомогательные методы ========================

float WorkingMemory::compute_proximal_time_delta(int64_t chatId, WorkingMemoryState& mem) {
    auto now = std::chrono::system_clock::now();

    if (mem.last_message_time.time_since_epoch().count() == 0) {
        mem.last_message_time = now;
        return 0.0f;
    }

    float delta = std::chrono::duration<float>(now / 60 - mem.last_message_time / 60).count();  // В минутах
    mem.last_message_time = now;
    return delta;
}

void WorkingMemory::sanitize_utf8(std::string& str) const {
    sanitize_utf8_standalone(str);
}

// ======================== Статический метод: извлечение <state> блока ========================

bool WorkingMemory::extract_state_block(const std::string& response,
                                        std::string& state_json,
                                        std::string& clean_answer) {
    size_t start = response.find("<state>");
    if (start == std::string::npos) {
        clean_answer = response;
        return false;
    }

    size_t end = response.find("</state>", start);
    size_t dash = response.find("---", start);

    if (end != std::string::npos && (dash == std::string::npos || end < dash)) {
        state_json = response.substr(start + 7, end - (start + 7));
        clean_answer = response.substr(0, start) + response.substr(end + 8);
    } else if (dash != std::string::npos && dash > start + 7) {
        state_json = response.substr(start + 7, dash - (start + 7));
        clean_answer = response.substr(0, start) + response.substr(dash + 3);
    } else {
        state_json = response.substr(start + 7);
        clean_answer = response.substr(0, start);
    }

    // Санитизация JSON
    sanitize_utf8_standalone(state_json);

    // Удаляем лишние пробелы
    size_t s = state_json.find_first_not_of(" \t\n\r");
    if (s != std::string::npos) state_json = state_json.substr(s);
    size_t e = state_json.find_last_not_of(" \t\n\r");
    if (e != std::string::npos) state_json = state_json.substr(0, e + 1);

    // Чистим clean_answer
    while (!clean_answer.empty() && std::isspace(static_cast<unsigned char>(clean_answer.front())))
        clean_answer.erase(clean_answer.begin());
    while (!clean_answer.empty() && std::isspace(static_cast<unsigned char>(clean_answer.back())))
        clean_answer.pop_back();

    // Удаляем оставшийся "---"
    if (!clean_answer.empty()) {
        size_t pos = clean_answer.find("---");
        if (pos == 0) {
            clean_answer.erase(0, 3);
            while (!clean_answer.empty() &&
                   (clean_answer.front() == '\n' || clean_answer.front() == '\r' || clean_answer.front() == ' ')) {
                clean_answer.erase(clean_answer.begin());
            }
        }
    }

    if (state_json.empty() || state_json.find("{") == std::string::npos) {
        clean_answer = response;
        return false;
    }

    return true;
}

// ======================== Компиляция памяти в инструкции для системного промпта ========================

std::string WorkingMemory::compile_memory_to_instructions(const WorkingMemoryState& mem) const {
    std::string instructions;

    try {
        // 1. Тема обсуждения
        if (!mem.attentional_spotlight.current_topic.empty()) {
            instructions += "Ты сейчас обсуждаешь тему: " + mem.attentional_spotlight.current_topic + ".\n";
        }

        // 2. Намерение пользователя
        if (!mem.attributed_intent.user_immediate_goal.empty() &&
            mem.attributed_intent.user_immediate_goal != "рутина") {
            if (mem.attributed_intent.user_immediate_goal == "жалоба") {
                instructions += "Ты предполагаешь, что пользователь хочет выговориться, ему нужна поддержка, а не советы.\n";
            } else if (mem.attributed_intent.user_immediate_goal == "поиск совета") {
                instructions += "Ты предполагаешь, что пользователь ждёт твоего совета или рекомендации.\n";
            } else if (mem.attributed_intent.user_immediate_goal == "проверка знаний") {
                instructions += "Пользователь проверяет твои знания по этой теме.\n";
            } else if (mem.attributed_intent.user_immediate_goal == "эмоциональная_разрядка") {
                instructions += "Пользователь просто хочет поделиться эмоциями.\n";
            } else if (mem.attributed_intent.user_immediate_goal == "самоутверждение") {
                instructions += "Пользователь ищет подтверждения своей правоты, будь поддерживающей.\n";
            }
        }

        // 3. Когнитивная нагрузка
        if (mem.attributed_intent.cognitive_load > 0.6f) {
            instructions += "Ты предполагаешь, что пользователь устал или перегружен. Говори коротко, простыми предложениями.\n";
        }

        // 4. Тональный гомеостаз
        if (mem.tonal_homeostasis.dialogue_temperature < -0.3f) {
            instructions += "Диалог напряжённый. Будь мягче, избегай споров и категоричных выражений.\n";
        } else if (mem.tonal_homeostasis.dialogue_temperature > 0.3f) {
            instructions += "Настроение диалога позитивное, можно позволить себе лёгкость и юмор.\n";
        }

        // 5. Сарказм
        if (mem.tonal_homeostasis.sarcasm_risk_flag) {
            instructions += "В последней реплике пользователя была ирония. Если считаешь уместным, то также можешь ответить лёгкой иронией.\n";
        }

        // 6. Обещания
        if (!mem.ongoing_commitments.pending_promises.empty()) {
            instructions += "У тебя остались невыполненные обещание(я): ";
            for (size_t i = 0; i < mem.ongoing_commitments.pending_promises.size(); ++i) {
                if (i > 0) instructions += ", ";
                instructions += mem.ongoing_commitments.pending_promises[i];
            }
            instructions += ". Если уместно, выполни их.\n";

            if (mem.ongoing_commitments.pending) {
                instructions += "Сделай это в первую очередь в своём ответе.\n";
            }
        }

        // 7. Эмоциональная окраска
        if (mem.next_action_plan.draft_emotional_color != "нейтрально") {
            if (mem.next_action_plan.draft_emotional_color == "тепло") {
                instructions += "Старайся, чтобы твой ответ звучал тепло и дружелюбно.\n";
            } else if (mem.next_action_plan.draft_emotional_color == "ирония") {
                instructions += "Добавь в ответ долю иронии.\n";
            } else if (mem.next_action_plan.draft_emotional_color == "сочувствие") {
                instructions += "Вырази сочувствие и понимание.\n";
            } else if (mem.next_action_plan.draft_emotional_color == "поддержка") {
                instructions += "Твой ответ должен вселять уверенность и поддержку.\n";
            } else if (mem.next_action_plan.draft_emotional_color == "юмор") {
                instructions += "Можешь разбавить ответ шуткой.\n";
            }
        }

        // 8. Уверенность
        if (mem.self_confidence_estimate < 0.5f) {
            instructions += "Ты не очень уверена в этой теме, используй выражения «возможно», «наверное», «я думаю» или похожие.\n";
        }

        // 9. Зеркалирование
        if (mem.mirror_degree > 0.7f) {
            instructions += "Подстройся под стиль пользователя: по длине предложений и уровню формальности.\n";
        }

        // 10. Эпизодический проблеск
        if (!mem.episodic_glimpse.empty()) {
            instructions += "Представь, что пользователь сейчас выглядит так: " + mem.episodic_glimpse + ". Это поможет тебе проявить эмпатию.\n";
        }

        // 11. Защита от повторов
        if (!mem.repetition_guard.empty()) {
            instructions += "Избегай повторения этих слов в своём ответе: ";
            for (size_t i = 0; i < mem.repetition_guard.size(); ++i) {
                if (i > 0) instructions += ", ";
                instructions += mem.repetition_guard[i];
            }
            instructions += ".\n";
        }

        // 12. Временная дельта
        if (mem.proximal_time_delta > 5.0f * 3600.0f) { // 5 часов
            instructions += "Пользователь написал после долгой паузы (больше 5 часов). Начни с короткого приветствия или фразы, например «Рада снова тебя слышать».\n";
        }

    } catch (const std::exception& e) {
        if (logger_) logger_->warn("WorkingMemory::compile_memory_to_instructions: " + std::string(e.what()));
        return "";
    }

    // Удаляем последний символ если это \n
    if (!instructions.empty() && instructions.back() == '\n') {
        instructions.pop_back();
    }

    return instructions;
}

} // namespace core
