// src/WorkingMemory.cpp
#include "core/WorkingMemory.h"
#include "core/SelfModelManager.h"
#include "EmbeddingClient.h"
#include "common/UserOutput.h"
#include "common/ILogger.h"
#include <fstream>
#include <filesystem>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <unordered_set>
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

void WorkingMemory::set_embedding_client(std::shared_ptr<EmbeddingClient> client) {
    embeddingClient_ = std::move(client);
}

void WorkingMemory::set_rebuild_intent_cache(bool rebuild) {
    rebuildIntentCache_ = rebuild;
}

// ======================== Базовые CRUD-методы ========================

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

void WorkingMemory::save_memory_internal(int64_t chatId, const State& mem) const {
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
    j["time_delta_history"] = mem.time_delta_history;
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

void WorkingMemory::load_memory_internal(int64_t chatId, State& mem) const {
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
        mem.time_delta_history = j.value("time_delta_history", std::vector<float>{});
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

float WorkingMemory::compute_delta(State& mem) {
    auto now = std::chrono::system_clock::now();

    if (mem.last_message_time.time_since_epoch().count() == 0) {
        mem.last_message_time = now;
        return 0.0f;
    }

    auto deltaSec = std::chrono::duration_cast<std::chrono::seconds>(
        now - mem.last_message_time).count();
    float deltaMinutes = static_cast<float>(deltaSec) / 60.0f;
    mem.last_message_time = now;

    // Добавляем в историю, ограничиваем до 5 элементов
    mem.time_delta_history.push_back(deltaMinutes);
    if (mem.time_delta_history.size() > 5) {
        mem.time_delta_history.erase(mem.time_delta_history.begin());
    }

    return deltaMinutes;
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

// ======================== ЕДИНЫЕ МЕТОДЫ ОБНОВЛЕНИЯ ========================

void WorkingMemory::update_on_user_message(int64_t chatId,
                                            const std::string& userText,
                                            const std::string& intent) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto& mem = memories_[chatId];

    // 1. Временная дельта (автоматически добавляется в историю внутри compute_delta)
    compute_delta(mem);

    // 2. Владение очередью
    mem.turn_ownership = "user";

    // 3. Стиль высказывания
    mem.proximal_triggers.last_user_utterance_style = determine_user_utterance_style(userText);

    // 4. Намерение пользователя
    std::string resolvedIntent = intent;
    if (resolvedIntent.empty()) {
        resolvedIntent = classify_intent(userText);
    }
    mem.attributed_intent.user_immediate_goal = resolvedIntent;

    // 5. Сарказм
    mem.tonal_homeostasis.sarcasm_risk_flag = detect_sarcasm(userText);

    // 6. Когнитивная нагрузка
    mem.attributed_intent.cognitive_load = estimate_cognitive_load(userText);

    if (logger_) {
        logger_->debug("[WorkingMemory] chat " + std::to_string(chatId) +
                       " intent=" + resolvedIntent +
                       " sarcasm=" + std::to_string(mem.tonal_homeostasis.sarcasm_risk_flag) +
                       " cogLoad=" + std::to_string(mem.attributed_intent.cognitive_load) +
                       " style=" + mem.proximal_triggers.last_user_utterance_style);
    }
}

void WorkingMemory::update_on_agent_response(int64_t chatId,
                                              const std::string& responseText,
                                              const std::string& userText) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto& mem = memories_[chatId];

    // 1. Уверенность
    mem.self_confidence_estimate = estimate_self_confidence(responseText);

    // 2. Тональный гомеостаз
    mem.tonal_homeostasis.dialogue_temperature = estimate_dialogue_temperature(responseText, mem.tonal_homeostasis.dialogue_temperature);

    // 3. Коммуникативный акт
    mem.next_action_plan.pending_communicative_act = estimate_pending_communicative_act(responseText);

    // 4. Зеркалирование
    mem.mirror_degree = estimate_mirror_degree(userText, responseText);

    // 5. Защита от повторов
    mem.repetition_guard = extract_significant_words(responseText);

    // 6. Обязательства
    update_commitments_on_reply(mem.ongoing_commitments.pending_promises,
                                 mem.ongoing_commitments.pending,
                                 responseText);

    if (logger_) {
        logger_->debug("[WorkingMemory::update_on_agent_response] chat " + std::to_string(chatId) +
                       " selfConf=" + std::to_string(mem.self_confidence_estimate) +
                       " temp=" + std::to_string(mem.tonal_homeostasis.dialogue_temperature) +
                       " act=" + mem.next_action_plan.pending_communicative_act +
                       " mirror=" + std::to_string(mem.mirror_degree) +
                       " repGuard=" + std::to_string(mem.repetition_guard.size()) +
                       " promises=" + std::to_string(mem.ongoing_commitments.pending_promises.size()) +
                       " pending=" + std::to_string(mem.ongoing_commitments.pending));
    }
}

void WorkingMemory::set_turn_ownership_agent(int64_t chatId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto& mem = memories_[chatId];
    mem.turn_ownership = "agent";
}

// ======================== Эвристики ========================

// --- Определение стиля высказывания пользователя ---
std::string WorkingMemory::determine_user_utterance_style(const std::string& text) const {
    std::string trimmed = text;
    {
        size_t start = trimmed.find_first_not_of(" \t\n\r");
        size_t end = trimmed.find_last_not_of(" \t\n\r");
        if (start == std::string::npos) trimmed = "";
        else trimmed = trimmed.substr(start, end - start + 1);
    }

    size_t no_space_len = 0;
    for (char c : trimmed) {
        if (!std::isspace(static_cast<unsigned char>(c))) no_space_len++;
    }

    auto has_emotional_marker = [](const std::string& s) -> bool {
        if (s.find("!!!") != std::string::npos) return true;
        if (s.find(":)") != std::string::npos || s.find(":-)") != std::string::npos ||
            s.find(":(") != std::string::npos || s.find(":-(") != std::string::npos) {
            return true;
        }
        static const char* emotional_words[] = {
            "круто", "ужасно", "невероятно", "отлично", "плохо", "великолепно",
            "ужас", "супер", "кошмар", "восхитительно", "прекрасно", "бесит",
            "злит", "рад", "грустно", "счастлив", "безумно", "огромно"
        };
        std::string lower = s;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        for (const auto* word : emotional_words) {
            if (lower.find(word) != std::string::npos) return true;
        }
        return false;
    };

    if (has_emotional_marker(trimmed)) return "emotional";

    bool ends_with_question = false;
    {
        size_t last = trimmed.find_last_not_of(" \t\n\r");
        if (last != std::string::npos && trimmed[last] == '?') ends_with_question = true;
    }
    bool has_question_word = (trimmed.find("кто") != std::string::npos ||
                              trimmed.find("что") != std::string::npos ||
                              trimmed.find("где") != std::string::npos ||
                              trimmed.find("когда") != std::string::npos ||
                              trimmed.find("почему") != std::string::npos ||
                              trimmed.find("как") != std::string::npos ||
                              trimmed.find("какой") != std::string::npos ||
                              trimmed.find("какая") != std::string::npos ||
                              trimmed.find("который") != std::string::npos ||
                              trimmed.find("чья") != std::string::npos ||
                              trimmed.find("чьё") != std::string::npos ||
                              trimmed.find("чьи") != std::string::npos);
    if (ends_with_question || has_question_word) return "question";

    if (trimmed.size() > 200) return "long";
    if (no_space_len < 20) return "short";

    static const char* formal_words[] = {
        "уважаемый", "уважаемая", "пожалуйста", "благодарю", "спасибо",
        "господин", "госпожа", "с уважением", "здоровья вам"
    };
    {
        std::string lower = trimmed;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        for (const auto* word : formal_words) {
            if (lower.find(word) != std::string::npos) return "formal";
        }
        std::vector<std::string> words;
        {
            std::istringstream iss(trimmed);
            std::string w;
            while (iss >> w) words.push_back(w);
        }
        if (words.size() >= 3) {
            int cap_count = 0;
            for (const auto& w : words) {
                if (!w.empty() && std::isupper(static_cast<unsigned char>(w[0]))) {
                    cap_count++;
                } else {
                    break;
                }
            }
            if (cap_count >= 2 && words.size() >= 3) return "formal";
        }
    }

    return "neutral";
}

// --- Обнаружение сарказма ---
bool WorkingMemory::detect_sarcasm(const std::string& text) const {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    int matchCount = 0;

    bool hasRussianQuotes = (text.find("«") != std::string::npos && text.find("»") != std::string::npos);
    bool hasEnglishQuotes = (text.find("\"") != std::string::npos);
    if (hasRussianQuotes || hasEnglishQuotes) matchCount++;

    static const char* sarcasm_markers[] = {
        "ага", "конечно", "ну-ну", "как же"
    };
    for (auto* m : sarcasm_markers) {
        if (lower.find(m) != std::string::npos) {
            matchCount++;
            break;
        }
    }

    {
        size_t last = text.find_last_not_of(" \t\n\r");
        if (last != std::string::npos && text[last] == '!') {
            size_t prev = text.find_last_of("!?.", last > 0 ? last - 1 : 0);
            if (prev == std::string::npos || (last - prev) > 10) {
                matchCount++;
            }
        }
    }

    static const char* positive_words[] = {
        "здорово", "классно", "отлично", "прекрасно", "замечательно",
        "блестяще", "восхитительно", "круто", "супер", "превосходно"
    };
    bool hasPositive = false;
    for (auto* w : positive_words) {
        if (lower.find(w) != std::string::npos) {
            hasPositive = true;
            break;
        }
    }
    bool hasContrast = (lower.find("но") != std::string::npos ||
                        lower.find("однако") != std::string::npos);
    if (hasPositive && hasContrast) matchCount++;

    return matchCount >= 2;
}

// --- Оценка когнитивной нагрузки ---
float WorkingMemory::estimate_cognitive_load(const std::string& text) const {
    size_t len = text.length();
    size_t sentences = 0;
    for (char c : text) {
        if (c == '.' || c == '!' || c == '?') sentences++;
    }

    double load = (static_cast<double>(len) / 300.0) + (static_cast<double>(sentences) / 10.0);
    load = std::min(1.0, load);

    if (logger_) logger_->debug("Cognitive load: " + std::to_string(load));
    return static_cast<float>(load);
}

// --- Оценка уверенности агента ---
float WorkingMemory::estimate_self_confidence(const std::string& text) const {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    double score = 0.7;

    static const char* unsure_words[] = {
        "возможно", "наверное", "может быть", "я думаю", "похоже", "вероятно",
        "кажется", "предположительно", "скорее всего", "видимо", "пожалуй"
    };
    int unsureCount = 0;
    for (auto* w : unsure_words) {
        if (lower.find(w) != std::string::npos) unsureCount++;
    }
    score -= unsureCount * 0.08;

    static const char* sure_words[] = {
        "точно", "безусловно", "несомненно", "очевидно", "точно знаю",
        "мне известно", "я знаю", "гарантирую", "подтверждаю"
    };
    int sureCount = 0;
    for (auto* w : sure_words) {
        if (lower.find(w) != std::string::npos) sureCount++;
    }
    score += sureCount * 0.07;

    return static_cast<float>(std::max(0.0, std::min(1.0, score)));
}

// --- Обновление тонального гомеостаза ---
float WorkingMemory::estimate_dialogue_temperature(const std::string& text, float currentTemp) const {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    double emotionScore = 0.0;

    static const char* positive_words[] = {
        "отлично", "замечательно", "рада", "здорово", "прекрасно", "восхитительно",
        "супер", "классно", "радость", "приятно", "хорошо", "благодарю",
        "спасибо", "люблю", "счастье", "восторг", "ура"
    };
    int posCount = 0;
    for (auto* w : positive_words) {
        if (lower.find(w) != std::string::npos) posCount++;
    }
    emotionScore += posCount * 0.15;

    static const char* negative_words[] = {
        "жаль", "плохо", "грустно", "раздражает", "печально", "горько",
        "обидно", "тяжело", "усталость", "беда", "проблема", "больно",
        "страшно", "тревожно", "разочарование", "тоска"
    };
    int negCount = 0;
    for (auto* w : negative_words) {
        if (lower.find(w) != std::string::npos) negCount++;
    }
    emotionScore -= negCount * 0.15;

    emotionScore = std::max(-1.0, std::min(1.0, emotionScore));

    float newTemp = currentTemp * 0.6f + static_cast<float>(emotionScore) * 0.4f;
    newTemp = std::max(-1.0f, std::min(1.0f, newTemp));

    if (logger_) logger_->debug("[DialogFields] dialogue temp: old=" + std::to_string(currentTemp) +
                   " emotion=" + std::to_string(emotionScore) + " new=" + std::to_string(newTemp));
    return newTemp;
}

// --- Оценка коммуникативного акта ---
std::string WorkingMemory::estimate_pending_communicative_act(const std::string& text) const {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    size_t lastChar = text.find_last_not_of(" \t\n\r");
    if (lastChar != std::string::npos && text[lastChar] == '?') {
        return "ожидаю_ответа";
    }

    static const char* return_phrases[] = {
        "вернёмся к этому позже", "расскажу в другой раз", "позже обсудим",
        "отложим это", "вернёмся к этому"
    };
    for (auto* p : return_phrases) {
        if (lower.find(p) != std::string::npos) return "возврат_к_теме";
    }

    static const char* action_phrases[] = {
        "напиши", "пришли", "позвони", "сообщи", "напиши мне", "позвони мне",
        "дай знать", "напомни", "скажи когда"
    };
    for (auto* p : action_phrases) {
        if (lower.find(p) != std::string::npos) return "запрос_действия";
    }

    static const char* closing_phrases[] = {
        "итак", "в общем", "резюмируя", "подводя итог", "таким образом"
    };
    for (auto* p : closing_phrases) {
        if (lower.find(p) != std::string::npos) return "завершение";
    }

    return "продолжение";
}

// --- Степень зеркалирования ---
float WorkingMemory::estimate_mirror_degree(const std::string& userText,
                                             const std::string& responseText) const {
    float lenUser = static_cast<float>(userText.size());
    float lenResponse = static_cast<float>(responseText.size());
    float maxLen = std::max(lenUser, lenResponse);
    float lenSim = maxLen > 0 ? 1.0f - std::abs(lenResponse - lenUser) / maxLen : 0.5f;

    auto countLongWords = [](const std::string& text) -> int {
        int count = 0;
        int total = 0;
        std::istringstream iss(text);
        std::string word;
        while (iss >> word) {
            total++;
            size_t start = word.find_first_of("abcdefghijklmnopqrstuvwxyzа-яА-ЯёЁ");
            size_t end = word.find_last_of("abcdefghijklmnopqrstuvwxyzа-яА-ЯёЁ");
            if (start != std::string::npos && end - start > 7) {
                count++;
            }
        }
        return total > 0 ? count : 0;
    };

    int longUser = countLongWords(userText);
    int longResponse = countLongWords(responseText);
    int totalUser = 0, totalResponse = 0;
    {
        std::istringstream iss1(userText), iss2(responseText);
        std::string w;
        while (iss1 >> w) totalUser++;
        while (iss2 >> w) totalResponse++;
    }

    float formalityUser = totalUser > 0 ? static_cast<float>(longUser) / totalUser : 0.0f;
    float formalityResponse = totalResponse > 0 ? static_cast<float>(longResponse) / totalResponse : 0.0f;
    float formSim = 1.0f - std::abs(static_cast<double>(formalityUser - formalityResponse));

    auto countExclam = [](const std::string& text) -> int {
        int c = 0;
        for (char ch : text) if (ch == '!') c++;
        return c;
    };
    int exclUser = countExclam(userText);
    int exclResp = countExclam(responseText);
    float exclSim = std::max(exclUser, exclResp) > 0
        ? 1.0f - std::abs(exclResp - exclUser) / std::max(exclUser, exclResp)
        : 0.8f;

    float mirror = (lenSim + static_cast<float>(formSim) + exclSim) / 3.0f;
    return std::max(0.0f, std::min(1.0f, mirror));
}

// --- Значимые слова для защиты от повторов ---
std::vector<std::string> WorkingMemory::extract_significant_words(const std::string& text) const {
    std::string lower = text;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    static const std::unordered_set<std::string> stopWords = {
        "и", "в", "не", "на", "с", "по", "к", "у", "о", "из", "от", "для",
        "что", "это", "как", "так", "все", "ещё", "уже", "тоже", "сейчас",
        "только", "мне", "тебе", "нам", "их", "он", "она", "оно", "они",
        "я", "ты", "мы", "вы", "а", "но", "или", "если", "потом", "потому",
        "потому_что", "ведь", "же", "ли", "бы", "да", "нет", "вот",
        "это", "такой", "такая", "такое", "такие", "тот", "та", "то", "те"
    };

    std::unordered_set<std::string> uniqueWords;
    std::istringstream iss(text);
    std::string word;
    while (iss >> word) {
        size_t start = word.find_first_of("abcdefghijklmnopqrstuvwxyzа-яА-ЯёЁ");
        size_t end = word.find_last_of("abcdefghijklmnopqrstuvwxyzа-яА-ЯёЁ");
        if (start == std::string::npos) continue;

        std::string clean = word.substr(start, end - start + 1);
        std::string cleanLower;
        std::transform(clean.begin(), clean.end(), std::back_inserter(cleanLower),
                       [](unsigned char c) { return std::tolower(c); });

        if (cleanLower.size() < 3) continue;
        if (stopWords.count(cleanLower) > 0) continue;

        uniqueWords.insert(cleanLower);
    }

    std::vector<std::string> result;
    int i = 0;
    for (const auto& w : uniqueWords) {
        if (i++ >= 2) break;
        result.push_back(w);
    }

    return result;
}

// --- Обновление обязательств ---
void WorkingMemory::update_commitments_on_reply(std::vector<std::string>& promises,
                                                 bool& pending,
                                                 const std::string& responseText) const {
    std::string lower = responseText;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    bool delaying = false;
    static const char* delay_phrases[] = {
        "расскажу позже", "позже расскажу", "вернусь к этому", "позже отвечу",
        "позже обсудим", "потом расскажу", "напишу потом"
    };
    for (auto* p : delay_phrases) {
        if (lower.find(p) != std::string::npos) {
            delaying = true;
            break;
        }
    }

    if (delaying) return;

    promises.clear();
    pending = false;
}

// ======================== Интенция (эмбеддинговый классификатор) ========================

std::string WorkingMemory::compute_sha256(const std::string& data) const {
    unsigned char hash[SHA256_DIGEST_LENGTH];
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (!ctx) return "";

    EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr);
    EVP_DigestUpdate(ctx, data.data(), data.size());
    unsigned int len = 0;
    EVP_DigestFinal_ex(ctx, hash, &len);
    EVP_MD_CTX_free(ctx);

    std::ostringstream oss;
    for (unsigned int i = 0; i < len; ++i) {
        oss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(hash[i]);
    }
    return oss.str();
}

bool WorkingMemory::load_intent_cache() {
    std::string cachePath = "../cache/intent_embeddings.json";
    std::ifstream file(cachePath);
    if (!file.is_open()) {
        if (logger_) logger_->debug("[IntentCache] Cache file not found");
        return false;
    }

    try {
        using json = nlohmann::json;
        json j;
        file >> j;

        if (!j.contains("embeddings") || !j["embeddings"].is_object()) {
            if (logger_) logger_->warn("[IntentCache] Cache file has no 'embeddings' section, rebuilding");
            return false;
        }

        for (auto& [intentName, embArr] : j["embeddings"].items()) {
            if (!embArr.is_array() || embArr.empty()) continue;
            std::vector<float> emb;
            for (const auto& v : embArr) {
                emb.push_back(static_cast<float>(v.get<double>()));
            }
            intentEmbeddings_[intentName] = std::move(emb);
        }

        std::string version = j.value("version", "unknown");
        std::string ts = j.value("timestamp", "unknown");
        std::string ch = j.value("config_hash", "none");
        if (logger_) logger_->info("[IntentCache] Loaded from cache (version=" + version +
                       ", hash=" + ch.substr(0, 16) + "..., timestamp=" + ts +
                       ", intents=" + std::to_string(intentEmbeddings_.size()) + ")");
        return true;
    } catch (const std::exception& e) {
        if (logger_) logger_->warn("[IntentCache] Failed to parse cache file: " + std::string(e.what()) +
                       ", rebuilding");
        return false;
    }
}

bool WorkingMemory::save_intent_cache() {
    std::string cachePath = "../cache/intent_embeddings.json";
    std::filesystem::create_directories("../cache");

    try {
        using json = nlohmann::json;
        json j;
        j["version"] = 1;

        std::string intentsPath = "../config/intents.json";
        std::ifstream intentsFile(intentsPath);
        if (intentsFile.is_open()) {
            std::stringstream buf;
            buf << intentsFile.rdbuf();
            j["config_hash"] = compute_sha256(buf.str());
            intentsFile.close();
        } else {
            j["config_hash"] = "no_config_file";
        }

        auto now = std::chrono::system_clock::now();
        auto time_t = std::chrono::system_clock::to_time_t(now);
        std::tm tm = *std::gmtime(&time_t);
        char timeBuf[64];
        std::strftime(timeBuf, sizeof(timeBuf), "%Y-%m-%dT%H:%M:%SZ", &tm);
        j["timestamp"] = std::string(timeBuf);

        json embeddings = json::object();
        for (auto& [name, emb] : intentEmbeddings_) {
            json arr = json::array();
            for (float v : emb) {
                arr.push_back(static_cast<double>(v));
            }
            embeddings[name] = arr;
        }
        j["embeddings"] = std::move(embeddings);

        std::ofstream file(cachePath);
        if (!file.is_open()) {
            if (logger_) logger_->warn("[IntentCache] Could not open cache file for writing: " + cachePath);
            return false;
        }
        file << j.dump(2);
        if (logger_) logger_->info("[IntentCache] Cache saved to " + cachePath +
                       " (" + std::to_string(intentEmbeddings_.size()) + " intents)");
        return true;
    } catch (const std::exception& e) {
        if (logger_) logger_->error("[IntentCache] Failed to save cache: " + std::string(e.what()));
        return false;
    }
}

void WorkingMemory::load_intent_examples() {
    if (!embeddingClient_) {
        if (logger_) logger_->warn("EmbeddingClient not available, intent classification disabled");
        load_default_intents();
        return;
    }

    if (!rebuildIntentCache_) {
        if (load_intent_cache()) {
            if (logger_) logger_->info("[IntentCache] Using cached intent embeddings");
            return;
        }
    } else {
        if (logger_) logger_->info("[IntentCache] Rebuild flag set, skipping cache");
    }

    std::string intentsPath = "../config/intents.json";
    std::ifstream intentsFile(intentsPath);
    if (!intentsFile.is_open()) {
        if (logger_) logger_->error("Could not open intents config: " + intentsPath +
                       ", loading default intents");
        load_default_intents();
        return;
    }

    std::stringstream buf;
    buf << intentsFile.rdbuf();
    std::string intentsContent = buf.str();
    std::string currentHash = compute_sha256(intentsContent);

    if (!rebuildIntentCache_) {
        std::string cachePath = "../cache/intent_embeddings.json";
        std::ifstream cacheFile(cachePath);
        if (cacheFile.is_open()) {
            try {
                using json = nlohmann::json;
                json j;
                cacheFile >> j;
                std::string cachedHash = j.value("config_hash", "");

                if (cachedHash == currentHash) {
                    if (logger_) logger_->info("[IntentCache] Hash match (" + currentHash.substr(0, 16) +
                                   "), using cached embeddings");
                    load_intent_cache();
                    return;
                } else {
                    if (logger_) logger_->info("[IntentCache] Hash mismatch: cache=" + cachedHash.substr(0, 16) +
                                   " vs current=" + currentHash.substr(0, 16) +
                                   ", rebuilding");
                }
            } catch (const std::exception& e) {
                if (logger_) logger_->warn("[IntentCache] Failed to read cache hash: " +
                               std::string(e.what()) + ", rebuilding");
            }
        }
    }

    if (logger_) logger_->info("[IntentCache] Building new intent embeddings from config...");
    intentEmbeddings_.clear();

    using json = nlohmann::json;
    json j = json::parse(intentsContent);

    for (auto& [intentName, examples] : j.items()) {
        std::vector<std::vector<float>> exampleEmbeddings;
        for (auto& example : examples) {
            std::string text = example.get<std::string>();
            auto emb = embeddingClient_->embed(text);
            if (!emb.empty()) {
                exampleEmbeddings.push_back(std::move(emb));
            }
        }

        if (exampleEmbeddings.empty()) {
            if (logger_) logger_->warn("No embeddings computed for intent: " + intentName);
            continue;
        }

        size_t dim = exampleEmbeddings[0].size();
        std::vector<float> averaged(dim, 0.0f);
        for (auto& e : exampleEmbeddings) {
            for (size_t i = 0; i < dim; ++i) {
                averaged[i] += e[i];
            }
        }
        for (size_t i = 0; i < dim; ++i) {
            averaged[i] /= exampleEmbeddings.size();
        }

        intentEmbeddings_[intentName] = std::move(averaged);
        if (logger_) logger_->info("[IntentCache] Computed embedding for: " + intentName +
                       " (" + std::to_string(exampleEmbeddings.size()) + " examples, dim=" +
                       std::to_string(dim) + ")");
    }

    if (!intentEmbeddings_.empty()) {
        save_intent_cache();
    } else {
        if (logger_) logger_->error("[IntentCache] No embeddings computed, intent classification unavailable");
    }
}

void WorkingMemory::load_default_intents() {
    if (!embeddingClient_) return;

    static const std::unordered_map<std::string, std::vector<std::string>> defaultIntents = {
        {"жалоба",    {"надоело", "устал", "бесит", "плохо", "грустно"}},
        {"поиск совета", {"что делать", "как быть", "посоветуй", "помоги"}},
        {"проверка знаний", {"ты знаешь", "объясни", "почему", "как работает"}},
        {"рутина",    {"привет", "пока", "спасибо", "как дела", "ок"}}
    };

    for (auto& [intentName, examples] : defaultIntents) {
        std::vector<std::vector<float>> exampleEmbeddings;
        for (auto& example : examples) {
            auto emb = embeddingClient_->embed(example);
            if (!emb.empty()) {
                exampleEmbeddings.push_back(std::move(emb));
            }
        }

        if (exampleEmbeddings.empty()) continue;

        size_t dim = exampleEmbeddings[0].size();
        std::vector<float> averaged(dim, 0.0f);
        for (auto& e : exampleEmbeddings) {
            for (size_t i = 0; i < dim; ++i) {
                averaged[i] += e[i];
            }
        }
        for (size_t i = 0; i < dim; ++i) {
            averaged[i] /= exampleEmbeddings.size();
        }

        intentEmbeddings_[intentName] = std::move(averaged);
        if (logger_) logger_->info("Loaded DEFAULT intent embedding for: " + intentName);
    }
}

double WorkingMemory::cosine_similarity(const std::vector<float>& a,
                                       const std::vector<float>& b) {
    if (a.size() != b.size() || a.empty()) return 0.0;

    double dot = 0.0, normA = 0.0, normB = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += static_cast<double>(a[i]) * b[i];
        normA += static_cast<double>(a[i]) * a[i];
        normB += static_cast<double>(b[i]) * b[i];
    }

    if (normA == 0.0 || normB == 0.0) return 0.0;
    return dot / (std::sqrt(normA) * std::sqrt(normB));
}

std::string WorkingMemory::classify_intent(const std::string& text) {
    if (!embeddingClient_) {
        if (logger_) logger_->warn("EmbeddingClient is null, intent classification skipped");
        return "";
    }

    if (intentEmbeddings_.empty()) {
        load_intent_examples();
        if (intentEmbeddings_.empty()) return "";
    }

    auto queryEmb = embeddingClient_->embed(text);
    if (queryEmb.empty()) return "";

    std::string bestIntent;
    double bestScore = 0.0;

    for (auto& [name, emb] : intentEmbeddings_) {
        double sim = cosine_similarity(queryEmb, emb);
        if (sim > bestScore) {
            bestScore = sim;
            bestIntent = name;
        }
    }

    if (logger_) logger_->debug("Intent: " + bestIntent + " (score: " + std::to_string(bestScore) + ")");

    if (bestScore >= intentThreshold_) {
        return bestIntent;
    }

    return "";
}

// ======================== Компиляция памяти в инструкции для системного промпта ========================

std::string WorkingMemory::compile_memory_instructions(const State& mem) const {
    std::string instructions;

    try {
        if (!mem.attentional_spotlight.current_topic.empty()) {
            instructions += "Ты сейчас обсуждаешь тему: " + mem.attentional_spotlight.current_topic + ".\n";
        }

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

        if (mem.attributed_intent.cognitive_load > 0.6f) {
            instructions += "Ты предполагаешь, что пользователь устал или перегружен. Говори коротко, простыми предложениями.\n";
        }

        if (mem.tonal_homeostasis.dialogue_temperature < -0.3f) {
            instructions += "Диалог напряжённый. Будь мягче, избегай споров и категоричных выражений.\n";
        } else if (mem.tonal_homeostasis.dialogue_temperature > 0.3f) {
            instructions += "Настроение диалога позитивное, можно позволить себе лёгкость и юмор.\n";
        }

        if (mem.tonal_homeostasis.sarcasm_risk_flag) {
            instructions += "В последней реплике пользователя была ирония. Если считаешь уместным, то также можешь ответить лёгкой иронией.\n";
        }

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

        if (mem.self_confidence_estimate < 0.5f) {
            instructions += "Ты не очень уверена в этой теме, используй выражения «возможно», «наверное», «я думаю» или похожие.\n";
        }

        if (mem.mirror_degree > 0.7f) {
            instructions += "Подстройся под стиль пользователя: по длине предложений и уровню формальности.\n";
        }

        if (!mem.episodic_glimpse.empty()) {
            instructions += "Представь, что пользователь сейчас выглядит так: " + mem.episodic_glimpse + ". Это поможет тебе проявить эмпатию.\n";
        }

        if (!mem.repetition_guard.empty()) {
            instructions += "Избегай повторения этих слов в своём ответе: ";
            for (size_t i = 0; i < mem.repetition_guard.size(); ++i) {
                if (i > 0) instructions += ", ";
                instructions += mem.repetition_guard[i];
            }
            instructions += ".\n";
        }

        // --- Анализ временных дельт (история пауз) ---
        if (!mem.time_delta_history.empty()) {
            const auto& history = mem.time_delta_history;
            int count = static_cast<int>(history.size());

            // Среднее значение
            float sum = 0.0f;
            for (float d : history) sum += d;
            float mean = sum / count;

            // Макс и мин
            float maxVal = history[0], minVal = history[0];
            for (float d : history) {
                if (d > maxVal) maxVal = d;
                if (d < minVal) minVal = d;
            }

            // Разброс: размах относительно среднего
            bool is_scattered = false;
            if (mean > 0.0f) {
                float scatter_ratio = (maxVal - minVal) / mean;
                if (scatter_ratio > 0.8f) {
                    is_scattered = true;
                }
            }

            // Тренд: суммируем направления всех соседних пар
            int trend;
            if (count >= 2) {
                for (int i = 1; i < count; i++) {
                    if (history[i - 1] > 0.0f) {
                        float ratio = history[i] / history[i - 1];
                        trend += ratio;
                    }
                }
            }

            // Последняя пауза
            float last_delta = history[count - 1];

            // --- Тренд растущий (+50%) ---
            if (trend > 1.5f && !is_scattered) {
                instructions += "Время ответа собеседника сильно растёт\n";
            }

            // --- Тренд убывающий (-50%) ---
            if (trend < 0.5f && !is_scattered) {
                instructions += "Время ответа собеседника сильно снижается\n";
            }

            // --- Разрозненность ---
            if (is_scattered) {
                instructions += "Разброс пауз собеседника очень велик\n";
            }

            // --- Средние паузы ---
            if (!is_scattered && mean < 1.0f) {
                instructions += "Ты замечаешь, что пользователь в среднем отвечает очень быстро\n";
            } else if (!is_scattered && mean > 15.0f) {
                instructions += "Ты замечаешь значительные, но не критичные паузы в ответах собеседника\n";
            }

            // --- Последняя пауза vs средняя (только если не разрозненная) ---
            if (!is_scattered && mean > 0.0f) {
                float ratio = last_delta / mean;
                if (ratio > 50.0f) {
                    instructions += "Последняя пауза в 50+ раз больше средней\n";
                } else if (ratio > 10.0f) {
                    instructions += "Последняя пауза в 10+ раз больше средней\n";
                } else if (ratio > 3.0f) {
                    instructions += "Последняя пауза в 3+ раз больше средней\n";
                }
            }

            // --- Градация последней паузы ---
            if (last_delta < 0.4f) {
                instructions += "Собеседник очень быстро тебе ответил\n";
            } else if (last_delta < 1.0f) {
                instructions += "Собеседник весьма быстро ответил\n";
            } else if (last_delta < 5.0f) {
                instructions += "Собеседник ответил не быстро\n";
            } else if (last_delta < 15.0f) {
                instructions += "Собеседник отвечал весьма долго на последнее сообщение\n";
            } else if (last_delta < 30.0f) {
                instructions += "Собеседник отвечал крайне долго на последнее сообщение\n";
            } else if (last_delta < 120.0f) {
                instructions += "Собеседник отвечал ооочень долго на последнее сообщение\n";
            }

            // --- > 5 часов: затираем историю ---
            if (last_delta > 300.0f) {
                mem.time_delta_history.clear();
                mem.time_delta_history.push_back(last_delta);
                instructions += "Собеседник ответил после очень длительной паузы, возможно прошлая тема диалога уже не актуальна\n";
            }
        }

    } catch (const std::exception& e) {
        if (logger_) logger_->warn("WorkingMemory::compile_memory_to_instructions: " + std::string(e.what()));
        return "";
    }

    if (!instructions.empty() && instructions.back() == '\n') {
        instructions.pop_back();
    }

    return instructions;
}

// ======================== Сборка полного системного промпта ========================

std::string WorkingMemory::compile_memory_to_instructions(
    int64_t chatId,
    const std::string& systemPrompt,
    const std::shared_ptr<SelfModelManager>& selfModel,
    std::shared_ptr<common::UserOutput> userOutput,
    std::shared_ptr<common::ILogger> logger) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = memories_.find(chatId);
    if (it == memories_.end()) {
        return systemPrompt;
    }

    std::string result = systemPrompt;

    if (selfModel && selfModel->hasState()) {
        result += "\n\nМоё текущее состояние/настроение:\n";
        result += selfModel->getDescription();

        const auto& interests = selfModel->getInterests();
        if (!interests.empty()) {
            result += "\nМои интересы: ";
            for (size_t i = 0; i < interests.size(); ++i) {
                if (i > 0) result += ", ";
                result += interests[i];
            }
        }

        const auto& goals = selfModel->getGoals();
        if (!goals.empty()) {
            result += "\nМои цели: ";
            for (size_t i = 0; i < goals.size(); ++i) {
                if (i > 0) result += ", ";
                result += goals[i];
            }
        }
    }

    std::string memoryInstructions = compile_memory_instructions(it->second);
    if (!memoryInstructions.empty()) {
        result += "\n\n=== РАБОЧАЯ ПАМЯТЬ ===\n\n" + memoryInstructions;
        if (userOutput) {
            userOutput->onSystemPrompt("\n\n=== РАБОЧАЯ ПАМЯТЬ ===\n\n" + memoryInstructions);
        }
        if (logger) {
            logger->debug("Compiled memory instructions (" + std::to_string(memoryInstructions.size()) +
                          " chars): " + memoryInstructions);
        }
    }

    result += "\n\n=== ОБЯЗАТЕЛЬНО ===\n"
              "Перед ответом напиши блок <state> с JSON  и ОБЯЗАТЕЛЬНО закрой его </state>, вот шаблон: "
              "<state>{\"current_topic\":\"краткая тема\",\"episodic_glimpse\":\"образ пользователя\","
              "\"pending_promises\":[],\"pending\":false,"
              "\"draft_emotional_color\":\"одно из: тепло/ирония/сочувствие/нейтрально/поддержка/юмор\"}</state>\n"
              "После </state> напиши --- и затем свой ответ. Этот блок не виден пользователю.";

    if (logger) {
        logger->debug("Full system prompt (" + std::to_string(result.size()) + " chars)");
    }

    return result;
}

} // namespace core
