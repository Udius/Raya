#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <chrono>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <atomic>
#include <thread>
#include <nlohmann/json.hpp>

namespace common {
    class ILogger;
    class UserOutput;
}

class EmbeddingClient;
class IOpenAIChat;
namespace faiss { class Index; }
#include "config/Config.h"

namespace core {

// ======================== Структура блока памяти ========================

struct MemoryBlock {
    int64_t     id;                 // уникальный ID блока
    std::string text;               // исходный текст
    std::string summary;            // сжатое резюме
    int64_t     chatId;             // ID чата, к которому относится
    int64_t     timestamp;          // метка времени (UNIX timestamp)
    double      importance;         // значимость (0.0 – 1.0)
    std::vector<std::string> tags;  // теги
    int         faissId;            // ID вектора в FAISS-индексе
    bool        deleted = false;    // ленивое удаление
    bool        permanent = false;  // защищён от удаления и слияния
    int         access_count = 0;   // сколько раз возвращён в retrieve
    int64_t     last_access_time = 0; // время последнего доступа (UNIX timestamp)

    // Сериализация в JSON
    nlohmann::json to_json() const;

    // Десериализация из JSON
    static MemoryBlock from_json(const nlohmann::json& j, int defaultFaissId = -1);
};

// ======================== Параметры поиска ========================

struct RetrieveParams {
    int64_t     chatId = -1;            // фильтровать по чату (-1 = без фильтра)
    int         topK = 5;               // желаемое число результатов
    int         topKExpandFactor = 3;   // множитель для предварительного поиска (topK * factor)
    std::vector<std::string> tags;      // теги для фильтрации (пересечение)
    int64_t     timeFrom = 0;           // временной диапазон: от (UNIX timestamp, 0 = без фильтра)
    int64_t     timeTo = 0;             // временной диапазон: до (UNIX timestamp, 0 = без фильтра)
};

// ======================== Класс-менеджер долгосрочной памяти ========================

class RAGMemory {
public:
    // Конструктор: data_dir — директория для файлов FAISS и метаданных
    RAGMemory(const std::string& data_dir,
              std::shared_ptr<EmbeddingClient> embeddingClient,
              std::shared_ptr<common::ILogger> logger,
              std::shared_ptr<common::UserOutput> userOutput,
              const config::RagConfig& ragConfig = {});

    // Деструктор: сохранение перед закрытием
    ~RAGMemory();

    // ---------- Зависимости ----------

    // Подключить LLM-клиент для суммаризации при консолидации
    void set_llm_client(std::shared_ptr<IOpenAIChat> client);

    // ---------- Сохранение ----------

    // Сохранить смысловой блок в долговременную память
    void store(const MemoryBlock& block);

    // ---------- Поиск ----------

    // Найти top-K наиболее релевантных блоков по текстовому запросу
    std::vector<MemoryBlock> retrieve(const std::string& query, const RetrieveParams& params = {});

    // ---------- Удаление ----------

    // Пометить блок как удалённый (ленивое удаление)
    bool remove(int64_t blockId);

    // ---------- Обновление ----------

    // Обновить текст и/или суммари блока — создаётся новый блок, старый помечается deleted
    int64_t update(int64_t blockId, const std::string& newText, const std::string& newSummary = "");

    // ---------- Консолидация ----------

    // Ручной запуск консолидации (в фоновом потоке)
    void consolidate_now();

    // ---------- Утилиты ----------

    void load();
    void save();
    size_t size() const;
    void clear();

private:
    // ========== Зависимости ==========
    std::string data_dir_;
    std::shared_ptr<EmbeddingClient> embeddingClient_;
    std::shared_ptr<common::ILogger> logger_;
    std::shared_ptr<common::UserOutput> userOutput_;
    std::shared_ptr<IOpenAIChat> llmClient_;
    config::RagConfig ragConfig_;

    // ========== Состояние ==========
    std::vector<MemoryBlock> blocks_;
    int64_t nextBlockId_ = 1;
    int nextFaissId_ = 0;
    std::unique_ptr<faiss::Index> faissIndexPtr_;
    int embedding_dim_ = 0;
    std::unordered_map<int, size_t> faissIdMap_;
    std::unordered_map<int64_t, size_t> idToIndex_;

    // ========== Консолидация ==========
    std::atomic<int> blocksSinceConsolidation_{0};
    std::atomic<bool> consolidationRunning_{false};

    // ========== Пути к файлам ==========
    std::string metadata_file_path() const;
    std::string faiss_index_file_path() const;

    // ========== Внутренние методы ==========

    std::vector<float> compute_embedding(const std::string& text);
    std::vector<float> normalize_embedding(const std::vector<float>& emb);
    double cosine_similarity(const std::vector<float>& a, const std::vector<float>& b) const;

    void load_metadata();
    void save_metadata() const;
    void init_faiss_index();
    void load_faiss_index();
    void save_faiss_index() const;
    void add_to_faiss(const std::vector<float>& embedding, int faissId);

    // ========== Консолидация (внутренние) ==========

    // Проверка триггеров и запуск консолидации в фоне
    void maybe_consolidate();

    // Реализация консолидации (7 этапов)
    void consolidate_impl();

    // Суммаризация кластера через LLM
    std::string summarize_cluster(const std::vector<std::string>& texts, bool use_llm);

    // ========== Чанкинг ==========

    // Разбить текст на смысловые чанки (предложения или слайды)
    std::vector<std::string> chunk_text(const std::string& text);

    // ========== Извлечение ключевых фраз ==========

    // Извлечь ключевые слова и биграммы из текста
    std::vector<std::string> extract_keyphrases(const std::string& text);

    // ========== Мьютекс ==========
    mutable std::mutex mutex_;
};

} // namespace core
