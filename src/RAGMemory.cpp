#include "core/RAGMemory.h"
#include "EmbeddingClient.h"
#include "IOpenAIChat.h"
#include "common/ILogger.h"
#include "common/UserOutput.h"
#include "config/Config.h"

#include <faiss/IndexFlat.h>
#include <faiss/IndexIDMap.h>
#include <faiss/index_io.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <sstream>
#include <unordered_set>
#include <string>

namespace fs = std::filesystem;

namespace core {

std::string keep_last_n_utf8(const std::string& str, size_t n);

// ======================== MemoryBlock: сериализация ========================

nlohmann::json MemoryBlock::to_json() const {
    nlohmann::json j;
    j["id"] = id;
    j["text"] = text;
    j["summary"] = summary;
    j["chatId"] = chatId;
    j["timestamp"] = timestamp;
    j["importance"] = importance;
    j["tags"] = tags;
    j["faissId"] = faissId;
    j["deleted"] = deleted;
    j["permanent"] = permanent;
    j["access_count"] = access_count;
    j["last_access_time"] = last_access_time;
    return j;
}

MemoryBlock MemoryBlock::from_json(const nlohmann::json& j, int defaultFaissId) {
    MemoryBlock block;
    block.id = j.value("id", 0);
    block.text = j.value("text", "");
    block.summary = j.value("summary", "");
    block.chatId = j.value("chatId", 0);
    block.timestamp = j.value("timestamp", 0);
    block.importance = j.value("importance", 0.5);
    block.tags = j.value("tags", std::vector<std::string>{});
    block.faissId = j.value("faissId", defaultFaissId);
    block.deleted = j.value("deleted", false);
    block.permanent = j.value("permanent", false);
    block.access_count = j.value("access_count", 0);
    block.last_access_time = j.value("last_access_time", 0);
    return block;
}

// ======================== RAGMemory: конструктор / деструктор ========================

RAGMemory::RAGMemory(const std::string& data_dir,
                     std::shared_ptr<EmbeddingClient> embeddingClient,
                     std::shared_ptr<common::ILogger> logger,
                     std::shared_ptr<common::UserOutput> userOutput,
                     const config::RagConfig& ragConfig)
    : data_dir_(data_dir),
      embeddingClient_(std::move(embeddingClient)),
      logger_(std::move(logger)),
      userOutput_(std::move(userOutput)),
      ragConfig_(ragConfig) {
    fs::create_directories(data_dir_);
    init_faiss_index();
}

RAGMemory::~RAGMemory() {
    save();
}

void RAGMemory::set_llm_client(std::shared_ptr<IOpenAIChat> client) {
    std::lock_guard<std::mutex> lock(mutex_);
    llmClient_ = std::move(client);
}

// ======================== Пути к файлам ========================

std::string RAGMemory::metadata_file_path() const {
    return data_dir_ + "/metadata.json";
}

std::string RAGMemory::faiss_index_file_path() const {
    return data_dir_ + "/faiss_index.faiss";
}

// ======================== Embedding ========================

std::vector<float> RAGMemory::compute_embedding(const std::string& text) {
    if (!embeddingClient_) {
        if (logger_) {
            logger_->error("RAGMemory: EmbeddingClient is null, cannot compute embedding");
        }
        return {};
    }
    return embeddingClient_->embed(text);
}

std::vector<float> RAGMemory::normalize_embedding(const std::vector<float>& emb) {
    if (emb.empty()) return {};

    // Вычисляем L2-норму
    float norm = 0.0f;
    for (float v : emb) {
        norm += v * v;
    }
    norm = std::sqrt(norm);

    if (norm == 0.0f) return emb;

    // Нормализуем
    std::vector<float> result(emb.size());
    for (size_t i = 0; i < emb.size(); ++i) {
        result[i] = emb[i] / norm;
    }
    return result;
}

double RAGMemory::cosine_similarity(const std::vector<float>& a, const std::vector<float>& b) const {
    double sum = 0.0;
    size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        sum += static_cast<double>(a[i]) * static_cast<double>(b[i]);
    }
    return sum;
}

// ======================== Чанкинг ========================

std::vector<std::string> RAGMemory::chunk_text(const std::string& text) {
    if (text.empty()) return {};

    // Разбиваем текст на предложения по '.', '!', '?', '…'
    std::vector<std::string> sentences;
    std::string current;

    for (size_t i = 0; i < text.size(); ++i) {
        current += text[i];

        // Конец предложения
        if (text[i] == '.' || text[i] == '!' || text[i] == '?' || text[i] == '\xe2\x80\xa6') {
            // Добавляем пробел если есть следующий символ
            if (i + 1 < text.size() && text[i + 1] != ' ') {
                current += ' ';
            }

            // Пропускаем пустые предложения и одинокие знаки препинания
            std::string trimmed = current;
            while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) {
                trimmed.pop_back();
            }
            
            if (!trimmed.empty() && trimmed.size() > 1) {
                sentences.push_back(current);
                current.clear();
            }
        }
    }

    // Добавляем остаток если есть
    if (!current.empty()) {
        std::string trimmed = current;
        while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) {
            trimmed.pop_back();
        }
        if (!trimmed.empty()) {
            sentences.push_back(current);
        }
    }

    if (sentences.empty()) return {};

    // Подсчёт токенов (эвристика: 1 токен ≈ 3.5 символа для русского текста)
    auto count_tokens = [](const std::string& s) -> int {
        return static_cast<int>(s.size() / 3.5) + 1;
    };

    int target_tokens = ragConfig_.chunk_size_tokens;       // 256
    int overlap_tokens = static_cast<int>(target_tokens * ragConfig_.chunk_overlap_ratio); // 15%

    // Группируем предложения в чанки по размеру токенов с overlap
    std::vector<std::string> chunks;
    std::string current_chunk;
    int current_tokens = 0;
    int overlap_buffer_tokens = 0; // сколько токенов overlap осталось "в буфере"

    for (const auto& sentence : sentences) {
        int sent_tokens = count_tokens(sentence);

        // Если это overlap-предложение (остаток от предыдущего чанка)
        if (overlap_buffer_tokens > 0) {
            current_chunk += sentence;
            current_tokens += sent_tokens;
            overlap_buffer_tokens -= sent_tokens;

            // Если overlap исчерпан, начинаем новый чанк
            if (overlap_buffer_tokens <= 0) {
                chunks.push_back(current_chunk);
                current_chunk = "";
                current_tokens = 0;
            }
            continue;
        }

        // Если предложение больше целевого размера — оставляем как есть
        if (sent_tokens > target_tokens && current_chunk.empty()) {
            chunks.push_back(sentence);
            continue;
        }

        // Если добавление предложения превысит лимит — сохраняем текущий чанк
        if (current_tokens + sent_tokens > target_tokens && !current_chunk.empty()) {
            chunks.push_back(current_chunk);

            // Вычисляем overlap: берём последние N символов, которые ≈ overlap_tokens токенов
            int overlap_chars = static_cast<int>(overlap_tokens * 3.5);
            if (current_chunk.size() > static_cast<size_t>(overlap_chars)) {
                // Берём последние overlap_chars символов
                //current_chunk = current_chunk.substr(current_chunk.size() - overlap_chars);
                current_chunk = keep_last_n_utf8(current_chunk, overlap_chars);
                current_tokens = count_tokens(current_chunk);
            } else {
                // Если чанк короткий, берём всё
                current_tokens = count_tokens(current_chunk);
            }
            overlap_buffer_tokens = 0;
        } else {
            current_chunk += sentence;
            current_tokens += sent_tokens;
        }
    }

    // Добавляем последний чанк если есть
    if (!current_chunk.empty()) {
        chunks.push_back(current_chunk);
    }

    return chunks;
}

// ======================== Извлечение ключевых фраз ========================

// Вспомогательная: определение, является ли слово стоп-словом
static bool is_stopword(const std::string& w) {
    static const std::unordered_set<std::string> stopwords = {
        "и", "в", "на", "с", "по", "к", "у", "из", "от", "до", "для",
        "не", "но", "или", "а", "то", "как", "что", "кто", "где",
        "куда", "откуда", "почему", "зачем", "когда", "который",
        "мой", "твой", "его", "её", "их", "этот", "тот", "такой",
        "все", "всё", "каждый", "такой", "самый", "уже", "ещё",
        "then", "and", "or", "but", "in", "on", "at", "to", "for",
        "of", "with", "by", "from", "is", "are", "was", "were",
        "be", "been", "being", "have", "has", "had", "do", "does",
        "did", "will", "would", "could", "should", "may", "might",
        "the", "a", "an", "this", "that", "these", "those", "it",
        "i", "you", "he", "she", "we", "they", "me", "him", "her"
    };
    return stopwords.count(w) > 0;
}

std::vector<std::string> RAGMemory::extract_keyphrases(const std::string& text) {
    if (text.empty()) return {};

    // 1. Токенизация: разбиваем на слова
    std::vector<std::string> words;
    std::string current;

    for (char c : text) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!current.empty()) {
                words.push_back(current);
                current.clear();
            }
        } else {
            current += c;
        }
    }
    if (!current.empty()) words.push_back(current);

    // 2. Удаление стоп-слов и пунктуации, нижний регистр
    std::vector<std::string> filtered;
    for (const auto& w : words) {
        if (w.empty()) continue;

        // Удаляем пунктуацию
        std::string clean;
        for (char c : w) {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '\'') {
                clean += std::tolower(static_cast<unsigned char>(c));
            }
        }
        if (clean.empty() || is_stopword(clean)) continue;
        if (clean.size() <= 1) continue; // слишком короткие слова

        filtered.push_back(clean);
    }

    if (filtered.empty()) return {text}; // fallback на весь текст

    // 3. Извлечение биграммов (пар соседних слов)
    std::vector<std::string> phrases;

    // Сначала добавляем одиночные слова (длина 2-5 символов — наиболее информативные)
    for (const auto& w : filtered) {
        if (w.size() >= 2 && w.size() <= 6) {
            phrases.push_back(w);
        }
    }

    // Затем биграммы
    for (size_t i = 0; i + 1 < filtered.size(); ++i) {
        phrases.push_back(filtered[i] + " " + filtered[i + 1]);
    }

    // Убираем дубликаты, сохраняя порядок
    std::vector<std::string> unique_phrases;
    std::unordered_set<std::string> seen;

    for (const auto& p : phrases) {
        if (seen.count(p)) continue;
        seen.insert(p);
        unique_phrases.push_back(p);
    }

    return unique_phrases;
}

// ======================== FAISS: инициализация ========================

void RAGMemory::init_faiss_index() {
    // Пытаемся загрузить существующий индекс
    const auto& indexPath = faiss_index_file_path();
    if (fs::exists(indexPath)) {
        load_faiss_index();
        return;
    }

    // Вычисляем тестовый эмбеддинг, чтобы определить размерность
    auto testEmbedding = compute_embedding("test_initialization");
    if (testEmbedding.empty()) {
        if (logger_) {
            logger_->error("RAGMemory: Cannot determine embedding dimension — EmbeddingClient returned empty vector");
        }
        throw std::runtime_error("RAGMemory: Failed to determine embedding dimension");
    }

    embedding_dim_ = static_cast<int>(testEmbedding.size());
    if (embedding_dim_ <= 0) {
        if (logger_) {
            logger_->error("RAGMemory: Invalid embedding dimension: " + std::to_string(embedding_dim_));
        }
        throw std::runtime_error("RAGMemory: Invalid embedding dimension");
    }

    // Создаём индекс с фиксированной размерностью
    if (logger_) {
        logger_->info("RAGMemory: Initialized FAISS index with dimension " + std::to_string(embedding_dim_));
    }

    faiss::IndexFlatIP* flatPtr = new faiss::IndexFlatIP(embedding_dim_);
    faissIndexPtr_ = std::make_unique<faiss::IndexIDMap>(flatPtr);
}

void RAGMemory::load_faiss_index() {
    const auto& indexPath = faiss_index_file_path();
    if (!fs::exists(indexPath)) {
        if (logger_) {
            logger_->warn("RAGMemory: FAISS index file does not exist: " + indexPath);
        }
        init_faiss_index();
        return;
    }

    try {
        faiss::Index* rawIndex = faiss::read_index(indexPath.c_str());

        // read_index восстановит ровно тот тип, который мы сохранили.
        // Мы сохраняем IndexIDMap → получаем IndexIDMap. Не нужно лишний раз оборачивать.
        faissIndexPtr_.reset(rawIndex);

        // Фиксируем размерность из загруженного индекса
        embedding_dim_ = faissIndexPtr_->d;

        if (logger_) {
            logger_->info("RAGMemory: Loaded FAISS index with " +
                          std::to_string(faissIndexPtr_->ntotal) + " vectors, dimension " +
                          std::to_string(embedding_dim_));
        }
    } catch (const std::exception& e) {
        if (logger_) {
            logger_->error(std::string("RAGMemory: Failed to load FAISS index: ") + e.what());
        }
        init_faiss_index();
    }
}

void RAGMemory::save_faiss_index() const {
    try {
        const auto& indexPath = faiss_index_file_path();
        faiss::write_index(faissIndexPtr_.get(), indexPath.c_str());
    } catch (const std::exception& e) {
        if (logger_) {
            logger_->error(std::string("RAGMemory: Failed to save FAISS index: ") + e.what());
        }
    }
}

void RAGMemory::add_to_faiss(const std::vector<float>& embedding, int faissId) {
    if (embedding.empty()) {
        if (logger_) {
            logger_->warn("RAGMemory: Cannot add empty embedding to FAISS index");
        }
        return;
    }

    // Проверяем размерность — индекс уже должен быть инициализирован
    if (embedding_dim_ == 0) {
        throw std::runtime_error("RAGMemory: FAISS index not initialized, cannot add embedding");
    }

    if (static_cast<int>(embedding.size()) != embedding_dim_) {
        std::string msg = "RAGMemory: Embedding dimension mismatch. "
                         "Expected " + std::to_string(embedding_dim_) +
                         ", got " + std::to_string(embedding.size());
        if (logger_) {
            logger_->error(msg);
        }
        throw std::runtime_error(msg);
    }

    faiss::idx_t faissIdx = static_cast<faiss::idx_t>(faissId);
    faissIndexPtr_->add_with_ids(1, embedding.data(), &faissIdx);
}

// ======================== Метаданные ========================

void RAGMemory::load_metadata() {
    const auto& metaPath = metadata_file_path();
    if (!fs::exists(metaPath)) {
        if (logger_) {
            logger_->info("RAGMemory: No metadata file found: " + metaPath);
        }
        return;
    }

    std::ifstream file(metaPath);
    if (!file.is_open()) {
        if (logger_) {
            logger_->error("RAGMemory: Failed to open metadata file: " + metaPath);
        }
        return;
    }

    try {
        nlohmann::json j;
        file >> j;

        auto arr = j["blocks"].get<nlohmann::json::array_t>();

        // Временные контейнеры для валидных блоков
        std::vector<MemoryBlock> validBlocks;
        std::unordered_set<int64_t> seenBlockIds;
        std::unordered_set<int> seenFaissIds;

        for (const auto& item : arr) {
            MemoryBlock block = MemoryBlock::from_json(item, -1);

            // Пропускаем блоки с отсутствующим faissId — они не связаны с FAISS-индексом
            if (block.faissId < 0) {
                if (logger_) {
                    logger_->warn("RAGMemory: Skipping block id=" + std::to_string(block.id) +
                                 " — missing or invalid faissId");
                }
                continue;
            }

            // Проверка дубликата block id
            if (seenBlockIds.count(block.id)) {
                if (logger_) {
                    logger_->warn("RAGMemory: Skipping block with duplicate id=" +
                                 std::to_string(block.id));
                }
                continue;
            }
            seenBlockIds.insert(block.id);

            // Проверка дубликата faissId
            if (seenFaissIds.count(block.faissId)) {
                if (logger_) {
                    logger_->warn("RAGMemory: Skipping block id=" + std::to_string(block.id) +
                                 " — duplicate faissId=" + std::to_string(block.faissId));
                }
                continue;
            }
            seenFaissIds.insert(block.faissId);

            validBlocks.push_back(block);
        }

        blocks_.swap(validBlocks);

        // Восстанавливаем счётчики и маппинги
        nextBlockId_ = 0;
        nextFaissId_ = 0;
        faissIdMap_.clear();
        idToIndex_.clear();

        size_t activeCount = 0;

        for (size_t i = 0; i < blocks_.size(); ++i) {
            const auto& block = blocks_[i];
            if (block.id >= nextBlockId_) {
                nextBlockId_ = block.id + 1;
            }
            if (block.faissId >= nextFaissId_) {
                nextFaissId_ = block.faissId + 1;
            }
            // В маппинги добавляем только неудалённые блоки
            if (!block.deleted) {
                faissIdMap_[block.faissId] = i;
                idToIndex_[block.id] = i;
                ++activeCount;
            }
        }

        if (logger_) {
            logger_->info("RAGMemory: Loaded " + std::to_string(blocks_.size()) +
                         " memory blocks (" + std::to_string(activeCount) + " active, " +
                         std::to_string(blocks_.size() - activeCount) + " deleted)" +
                         (blocks_.size() < arr.size() ?
                          " (skipped " + std::to_string(arr.size() - blocks_.size()) + " invalid)" : ""));
        }
    } catch (const std::exception& e) {
        if (logger_) {
            logger_->error(std::string("RAGMemory: Failed to load metadata: ") + e.what());
        }
        blocks_.clear();
    }
}

void RAGMemory::save_metadata() const {
    nlohmann::json j;
    nlohmann::json arr = nlohmann::json::array();

    for (const auto& block : blocks_) {
        arr.push_back(block.to_json());
    }

    j["blocks"] = arr;
    j["nextBlockId"] = nextBlockId_;
    j["nextFaissId"] = nextFaissId_;

    std::ofstream file(metadata_file_path());
    if (!file.is_open()) {
        if (logger_) {
            logger_->error("RAGMemory: Failed to save metadata file: " + metadata_file_path());
        }
        return;
    }

    file << j.dump(2);
    file.close();
}

// ======================== store ========================

void RAGMemory::store(const MemoryBlock& block) {
    std::lock_guard<std::mutex> lock(mutex_);

    // Разбиваем текст на чанки
    auto chunks = chunk_text(block.text);
    if (chunks.empty()) {
        if (logger_) {
            logger_->warn("RAGMemory: store — empty text after chunking");
        }
        return;
    }

    int storedCount = 0;

    for (const auto& chunk : chunks) {
        // Вычисляем эмбеддинг для чанка
        auto embedding = compute_embedding(chunk);
        if (embedding.empty()) {
            if (logger_) {
                logger_->error("RAGMemory: Failed to compute embedding for chunk");
            }
            continue;
        }

        // Нормализуем для корректного косинусного сходства
        embedding = normalize_embedding(embedding);

        // Создаём копию блока с присвоенными ID
        MemoryBlock newBlock = block;
        newBlock.id = nextBlockId_++;
        newBlock.faissId = nextFaissId_++;
        newBlock.text = chunk;
        newBlock.deleted = false;
        newBlock.timestamp = std::chrono::duration_cast<std::chrono::seconds>(
                                 std::chrono::system_clock::now().time_since_epoch())
                                 .count();

        // Если summary не задан — используем текст чанка
        if (newBlock.summary.empty()) {
            newBlock.summary = newBlock.text;
        }

        // Добавляем в FAISS
        add_to_faiss(embedding, newBlock.faissId);

        // Добавляем в список и оба маппинга
        blocks_.push_back(newBlock);
        faissIdMap_[newBlock.faissId] = blocks_.size() - 1;
        idToIndex_[newBlock.id] = blocks_.size() - 1;

        ++storedCount;
    }

    // Сохраняем на диск
    save_metadata();
    save_faiss_index();

    if (logger_) {
        logger_->debug("RAGMemory: Stored " + std::to_string(storedCount) +
                      " chunks from block (total blocks: " + std::to_string(blocks_.size()) + ")");
    }

    blocksSinceConsolidation_ += storedCount;
    maybe_consolidate();
}

// ======================== retrieve ========================

std::vector<MemoryBlock> RAGMemory::retrieve(const std::string& query, const RetrieveParams& params) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (blocks_.empty()) {
        return {};
    }

    if (!embeddingClient_) {
        if (logger_) {
            logger_->error("RAGMemory: EmbeddingClient not available for retrieve");
        }
        return {};
    }

    int topK = params.topK;
    if (topK <= 0) {
        topK = 5;
    }

    int expandFactor = params.topKExpandFactor;
    if (expandFactor <= 0) {
        expandFactor = 3;
    }

    // Извлекаем ключевые фразы из запроса
    auto keyphrases = extract_keyphrases(query);
    if (keyphrases.empty()) {
        return {};
    }

    // Словарь: faissId -> {result, totalScore, matchCount}
    struct SearchResult {
        MemoryBlock block;
        double score;
        int matches;
    };

    std::unordered_map<int, SearchResult> results;

    // Ищем по каждой ключевой фразе
    int k = std::min(topK * expandFactor, static_cast<int>(blocks_.size()));

    for (const auto& phrase : keyphrases) {
        // Вычисляем эмбеддинг фразы
        auto queryEmbedding = compute_embedding(phrase);
        if (queryEmbedding.empty()) {
            continue;
        }

        // Нормализуем
        queryEmbedding = normalize_embedding(queryEmbedding);

        // Ищем в FAISS
        std::vector<float> distances(k);
        std::vector<faiss::idx_t> labels(k);

        faissIndexPtr_->search(1, queryEmbedding.data(), k, distances.data(), labels.data());

        // Обрабатываем результаты
        for (int i = 0; i < k; ++i) {
            if (labels[i] < 0) continue;

            auto it = faissIdMap_.find(static_cast<int>(labels[i]));
            if (it == faissIdMap_.end()) continue;

            const MemoryBlock& block = blocks_[it->second];

            // --- Фильтр: deleted ---
            if (block.deleted) continue;

            // --- Фильтр: chatId ---
            //if (params.chatId >= 0 && block.chatId != params.chatId) continue;

            // --- Фильтр: tags ---
            if (!params.tags.empty()) {
                bool hasTag = false;
                for (const auto& tag : params.tags) {
                    for (const auto& blockTag : block.tags) {
                        if (blockTag == tag) { hasTag = true; break; }
                    }
                    if (hasTag) break;
                }
                if (!hasTag) continue;
            }

            // --- Фильтр: timeFrom ---
            if (params.timeFrom > 0 && block.timestamp < params.timeFrom) continue;

            // --- Фильтр: timeTo ---
            if (params.timeTo > 0 && block.timestamp > params.timeTo) continue;

            // Кандидат прошёл фильтрацию
            int faissId = static_cast<int>(labels[i]);
            double dist = distances[i];

            auto& entry = results[faissId];
            if (entry.block.id == 0) {
                // Новый результат
                entry.block = block;
                entry.score = dist;
                entry.matches = 1;
            } else {
                // Уже есть — повышаем счётчик совпадений и усредняем score
                entry.matches++;
                entry.score = (entry.score + dist) / 2.0;
            }
        }
    }

    // Преобразуем в вектор и ранжируем
    std::vector<MemoryBlock> candidates;
    candidates.reserve(results.size());

    for (auto& [faissId, entry] : results) {
        MemoryBlock result = entry.block;
        // Итоговый score: базовая близость + бонус за количество совпадений
        result.importance = entry.score * (1.0 + 0.2 * (entry.matches - 1));
        candidates.push_back(result);
    }

    // Сортируем по importance (убывание)
    std::sort(candidates.begin(), candidates.end(),
              [](const MemoryBlock& a, const MemoryBlock& b) {
                  return a.importance > b.importance;
              });

    // Ограничиваем до topK
    if (static_cast<int>(candidates.size()) > topK) {
        candidates.resize(topK);
    }

    if (logger_) {
        logger_->debug("RAGMemory: Retrieved " + std::to_string(candidates.size()) +
                      " blocks for query (keyphrases: " + std::to_string(keyphrases.size()) + ")");
    }

    return candidates;
}

// ======================== remove ========================

bool RAGMemory::remove(int64_t blockId) {
    std::lock_guard<std::mutex> lock(mutex_);

    auto it = idToIndex_.find(blockId);
    if (it == idToIndex_.end()) {
        // Блок не найден или уже удалён
        return false;
    }

    size_t idx = it->second;
    MemoryBlock& block = blocks_[idx];

    // Проверяем, не удалён ли уже
    if (block.deleted) {
        return false;
    }

    // Ленивое удаление
    block.deleted = true;

    // Удаляем из маппингов
    faissIdMap_.erase(block.faissId);
    idToIndex_.erase(blockId);

    // Сохраняем метаданные (FAISS-индекс не трогаем — вектор остаётся, будет игнорироваться)
    save_metadata();

    if (logger_) {
        logger_->debug("RAGMemory: Removed block id=" + std::to_string(blockId) +
                      " faissId=" + std::to_string(block.faissId));
    }

    return true;
}

// ======================== update ========================

int64_t RAGMemory::update(int64_t blockId, const std::string& newText, const std::string& newSummary) {
    std::lock_guard<std::mutex> lock(mutex_);

    auto it = idToIndex_.find(blockId);
    if (it == idToIndex_.end()) {
        if (logger_) {
            logger_->warn("RAGMemory: update — block id=" + std::to_string(blockId) +
                         " not found or deleted");
        }
        return -1;
    }

    size_t oldIdx = it->second;
    MemoryBlock& oldBlock = blocks_[oldIdx];

    if (oldBlock.deleted) {
        if (logger_) {
            logger_->warn("RAGMemory: update — block id=" + std::to_string(blockId) +
                         " is already deleted");
        }
        return -1;
    }

    // Вычисляем эмбеддинг для нового текста
    auto embedding = compute_embedding(newText);
    if (embedding.empty()) {
        if (logger_) {
            logger_->error("RAGMemory: update — failed to compute embedding for new text");
        }
        return -1;
    }

    embedding = normalize_embedding(embedding);

    // Создаём новый блок на основе старого
    MemoryBlock newBlock = oldBlock;
    newBlock.id = nextBlockId_++;
    newBlock.faissId = nextFaissId_++;
    newBlock.text = newText;
    newBlock.summary = newSummary.empty() ? newText : newSummary;
    newBlock.deleted = false;
    newBlock.timestamp = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();

    // Добавляем новый вектор в FAISS
    add_to_faiss(embedding, newBlock.faissId);

    // Добавляем новый блок в список и маппинги
    blocks_.push_back(newBlock);
    faissIdMap_[newBlock.faissId] = blocks_.size() - 1;
    idToIndex_[newBlock.id] = blocks_.size() - 1;

    // Помечаем старый блок как удалённый
    oldBlock.deleted = true;
    faissIdMap_.erase(oldBlock.faissId);
    idToIndex_.erase(blockId);

    // Сохраняем на диск
    save_metadata();
    save_faiss_index();

    if (logger_) {
        logger_->debug("RAGMemory: Updated block id=" + std::to_string(blockId) +
                      " -> new id=" + std::to_string(newBlock.id) +
                      " faissId=" + std::to_string(newBlock.faissId));
    }

    return newBlock.id;
}

// ======================== Консолидация ========================

void RAGMemory::maybe_consolidate() {
    if (consolidationRunning_.load()) {
        return;
    }

    bool shouldConsolidate = false;

    // Триггер 1: добавлено >= consolidation_interval_blocks блоков
    if (blocksSinceConsolidation_.load() >= ragConfig_.consolidation_interval_blocks) {
        shouldConsolidate = true;
    }

    // Триггер 2: размер FAISS-индекса превысил max_faiss_vectors
    if (faissIndexPtr_ && faissIndexPtr_->ntotal >= ragConfig_.max_faiss_vectors) {
        shouldConsolidate = true;
    }

    if (shouldConsolidate) {
        consolidate_now();
    }
}

void RAGMemory::consolidate_now() {
    bool expected = false;
    if (!consolidationRunning_.compare_exchange_strong(expected, true)) {
        if (logger_) {
            logger_->info("RAGMemory: Consolidation already running, skipping");
        }
        return;
    }

    // Запуск в фоновом потоке
    std::thread([this]() {
        try {
            consolidate_impl();
        } catch (const std::exception& e) {
            if (logger_) {
                logger_->error(std::string("RAGMemory: Consolidation failed: ") + e.what());
            }
        }
        consolidationRunning_.store(false);
    }).detach();
}

// --- Вспомогательная структура для результатов слияния ---

struct MergedBlockInfo {
    std::string text;
    std::string summary;
    std::vector<std::string> tags;
    double importance;
    int64_t chatId;
    std::vector<int64_t> sourceIds;
    std::vector<float> embedding;  // предвычисленный эмбеддинг
};

std::string RAGMemory::summarize_cluster(const std::vector<std::string>& texts, bool use_llm) {
    if (use_llm && !llmClient_) {
        if (logger_) {
            logger_->warn("RAGMemory: LLM client not set — falling back to simple concatenation for cluster summary");
        }
    }

    if (!use_llm || !llmClient_) {
        // Fallback: простая конкатенация
        std::string combined;
        for (size_t i = 0; i < texts.size(); ++i) {
            combined += "[" + std::to_string(i + 1) + "] " + texts[i] + "\n\n";
        }
        return combined;
    }

    std::string combinedText;
    for (size_t i = 0; i < texts.size(); ++i) {
        combinedText += "[" + std::to_string(i + 1) + "] " + texts[i] + "\n\n";
    }

    std::string prompt = "Суммаризируй следующие фрагменты, выделив главное и устранив повторы. "
                         "Сохрани факты, имена, ключевые детали.\n\n" + combinedText;

    IOpenAIChat::Session session;
    session.systemPrompt = "Ты — ассистент, который суммаризирует фрагменты диалогов.";
    session.messages.push_back({IOpenAIChat::Role::User, prompt, ""});

    try {
        auto response = llmClient_->chat(session);
        return response.content;
    } catch (const std::exception& e) {
        if (logger_) {
            logger_->warn(std::string("RAGMemory: LLM summarization failed, using fallback: ") + e.what());
        }
        // Fallback: первый текст
        return texts.empty() ? "" : texts[0];
    }
}

void RAGMemory::consolidate_impl() {
    if (logger_) {
        logger_->info("RAGMemory: Consolidation started");
    }

    int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    // ========== Phase 1: Снимок активных блоков ==========

    std::vector<MemoryBlock> snapshot;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& block : blocks_) {
            if (!block.deleted) {
                snapshot.push_back(block);
            }
        }
    }

    if (snapshot.empty()) {
        if (logger_) {
            logger_->info("RAGMemory: Consolidation — no active blocks, skipping");
        }
        blocksSinceConsolidation_.store(0);
        return;
    }

    // Запоминаем ID блоков из снимка для последующего сравнения
    std::unordered_set<int64_t> snapshotIds;
    for (const auto& block : snapshot) {
        snapshotIds.insert(block.id);
    }

    // ========== Stage 1: Пересчёт utility, маркировка на удаление ==========

    std::unordered_set<int64_t> toDelete;

    for (const auto& block : snapshot) {
        if (block.permanent) continue;

        double access_freq = std::min(block.access_count / 10.0, 1.0);
        double recency = 0.0;
        if (block.last_access_time > 0) {
            recency = std::max(0.0, 1.0 - static_cast<double>(now - block.last_access_time) / (30.0 * 86400.0));
        }

        double utility = 0.5 * block.importance + 0.3 * access_freq + 0.2 * recency;

        if (utility < ragConfig_.utility_threshold) {
            toDelete.insert(block.id);
        }
    }

    if (logger_) {
        logger_->info("RAGMemory: Consolidation stage 1 — " +
                      std::to_string(toDelete.size()) + " blocks marked for deletion");
    }

    // ========== Stage 2: (удаление применяется в Phase 3) ==========

    // ========== Stage 3: Группировка похожих блоков для слияния ==========

    // Блоки, доступные для слияния (не permanent, не помечены на удаление)
    std::vector<MemoryBlock> eligible;
    for (const auto& block : snapshot) {
        if (block.permanent) continue;
        if (toDelete.count(block.id)) continue;
        eligible.push_back(block);
    }

    // Группировка по тегам
    std::unordered_map<std::string, std::vector<size_t>> tagGroups;
    for (size_t i = 0; i < eligible.size(); ++i) {
        for (const auto& tag : eligible[i].tags) {
            tagGroups[tag].push_back(i);
        }
    }

    // Union-Find для кластеризации
    std::vector<int> parent(eligible.size());
    for (size_t i = 0; i < eligible.size(); ++i) parent[i] = static_cast<int>(i);

    auto find = [&](int x) -> int {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    auto unite = [&](int x, int y) {
        x = find(x); y = find(y);
        if (x != y) parent[x] = y;
    };

    // Попарное сравнение внутри каждой группы тегов
    for (const auto& [tag, indices] : tagGroups) {
        if (indices.size() < 2) continue;

        // Вычисляем эмбеддинги для блоков группы
        std::vector<std::vector<float>> embeddings(indices.size());
        for (size_t i = 0; i < indices.size(); ++i) {
            auto emb = compute_embedding(eligible[indices[i]].text);
            embeddings[i] = normalize_embedding(emb);
        }

        for (size_t i = 0; i < indices.size(); ++i) {
            for (size_t j = i + 1; j < indices.size(); ++j) {
                // Слияние только в пределах одного чата
                if (eligible[indices[i]].chatId != eligible[indices[j]].chatId) continue;

                double sim = cosine_similarity(embeddings[i], embeddings[j]);
                if (sim > ragConfig_.similarity_threshold) {
                    unite(static_cast<int>(indices[i]), static_cast<int>(indices[j]));
                }
            }
        }
    }

    // Сборка кластеров
    std::unordered_map<int, std::vector<size_t>> clusterMap;
    for (size_t i = 0; i < eligible.size(); ++i) {
        clusterMap[find(static_cast<int>(i))].push_back(i);
    }

    // Кластеры с > 1 блока
    std::vector<std::vector<size_t>> mergeClusters;
    for (const auto& [root, members] : clusterMap) {
        if (members.size() > 1) {
            mergeClusters.push_back(members);
        }
    }

    if (logger_) {
        logger_->info("RAGMemory: Consolidation stage 3 — " +
                      std::to_string(mergeClusters.size()) + " clusters for merging");
    }

    // ========== Stage 4: Суммаризация через LLM ==========

    std::vector<MergedBlockInfo> mergedBlocks;

    if (ragConfig_.use_llm_for_summary) {
        for (const auto& cluster : mergeClusters) {
            // Проверка одинакового chatId
            int64_t chatId = eligible[cluster[0]].chatId;
            bool sameChat = true;
            for (size_t i = 1; i < cluster.size(); ++i) {
                if (eligible[cluster[i]].chatId != chatId) {
                    sameChat = false;
                    break;
                }
            }
            if (!sameChat) continue;

            // Сборка текстов
            std::vector<std::string> texts;
            for (size_t i = 0; i < cluster.size(); ++i) {
                const auto& block = eligible[cluster[i]];
                texts.push_back(block.summary.empty() ? block.text : block.summary);
            }

            // LLM-суммаризация
            std::string summary = summarize_cluster(texts, true);

            // Сбор общих тегов
            std::unordered_set<std::string> tagSet;
            double maxImportance = 0.0;
            std::vector<int64_t> sourceIds;
            for (size_t i = 0; i < cluster.size(); ++i) {
                const auto& block = eligible[cluster[i]];
                for (const auto& t : block.tags) tagSet.insert(t);
                maxImportance = std::max(maxImportance, block.importance);
                sourceIds.push_back(block.id);
            }

            // Предвычисление эмбеддинга для нового блока
            auto emb = normalize_embedding(compute_embedding(summary));

            MergedBlockInfo merged;
            merged.text = summary;
            merged.summary = summary;
            merged.tags = std::vector<std::string>(tagSet.begin(), tagSet.end());
            merged.importance = maxImportance;
            merged.chatId = chatId;
            merged.sourceIds = sourceIds;
            merged.embedding = emb;
            mergedBlocks.push_back(merged);
        }

        if (logger_) {
            logger_->info("RAGMemory: Consolidation stage 4 — " +
                          std::to_string(mergedBlocks.size()) + " merged blocks created");
        }
    } else {
        if (logger_) {
            logger_->info("RAGMemory: Consolidation stage 4 — LLM disabled, skipping merge");
        }
    }

    // ========== Stage 5: (создание новых блоков — применяется в Phase 3) ==========

    // ========== Phase 3: Применение изменений и перестройка индекса ==========

    std::vector<std::vector<float>> newEmbeddings;  // эмбеддинги для всех активных блоков
    std::vector<size_t> activeIndices;              // индексы в blocks_ для каждого эмбеддинга

    {
        std::lock_guard<std::mutex> lock(mutex_);

        // --- Stage 2: Применение удалений ---
        for (int64_t blockId : toDelete) {
            auto it = idToIndex_.find(blockId);
            if (it != idToIndex_.end()) {
                size_t idx = it->second;
                if (!blocks_[idx].deleted) {
                    blocks_[idx].deleted = true;
                    faissIdMap_.erase(blocks_[idx].faissId);
                    idToIndex_.erase(blockId);
                }
            }
        }

        // --- Stage 5: Применение слияний ---
        std::unordered_set<int64_t> mergedSourceIds;
        for (const auto& merged : mergedBlocks) {
            for (int64_t srcId : merged.sourceIds) {
                mergedSourceIds.insert(srcId);
                auto it = idToIndex_.find(srcId);
                if (it != idToIndex_.end()) {
                    size_t idx = it->second;
                    if (!blocks_[idx].deleted) {
                        blocks_[idx].deleted = true;
                        faissIdMap_.erase(blocks_[idx].faissId);
                        idToIndex_.erase(srcId);
                    }
                }
            }
        }

        // Добавляем новые объединённые блоки
        std::unordered_set<int64_t> newlyMergedIds;
        for (const auto& merged : mergedBlocks) {
            MemoryBlock newBlock;
            newBlock.id = nextBlockId_++;
            newBlock.text = merged.text;
            newBlock.summary = merged.summary;
            newBlock.chatId = merged.chatId;
            newBlock.timestamp = now;
            newBlock.importance = merged.importance;
            newBlock.tags = merged.tags;
            newBlock.deleted = false;
            newBlock.permanent = false;
            newBlock.access_count = 0;
            newBlock.last_access_time = 0;
            blocks_.push_back(newBlock);
            newlyMergedIds.insert(newBlock.id);
            idToIndex_[newBlock.id] = blocks_.size() - 1;
        }

        // --- Stage 6: Перестройка FAISS-индекса ---

        faiss::IndexFlatIP* flatPtr = new faiss::IndexFlatIP(embedding_dim_);
        auto newIndex = std::make_unique<faiss::IndexIDMap>(flatPtr);

        faissIdMap_.clear();

        int newFaissId = 0;
        bool rebuildFailed = false;

        for (size_t i = 0; i < blocks_.size(); ++i) {
            if (blocks_[i].deleted) continue;

            std::vector<float> emb;

            // Если блок — новый объединённый — используем предвычисленный эмбеддинг
            bool foundMerged = false;
            if (newlyMergedIds.count(blocks_[i].id)) {
                for (const auto& merged : mergedBlocks) {
                    if (merged.text == blocks_[i].text) {
                        emb = merged.embedding;
                        foundMerged = true;
                        break;
                    }
                }
            }

            if (!foundMerged) {
                emb = normalize_embedding(compute_embedding(blocks_[i].text));
            }

            if (emb.empty()) {
                if (logger_) {
                    logger_->warn("RAGMemory: Consolidation — empty embedding for block id=" +
                                  std::to_string(blocks_[i].id) + ", skipping");
                }
                continue;
            }

            try {
                faiss::idx_t faissIdx = static_cast<faiss::idx_t>(newFaissId);
                newIndex->add_with_ids(1, emb.data(), &faissIdx);
                blocks_[i].faissId = newFaissId;
                faissIdMap_[newFaissId] = i;
                idToIndex_[blocks_[i].id] = i;
                newFaissId++;
            } catch (const std::exception& e) {
                if (logger_) {
                    logger_->error("RAGMemory: Consolidation — failed to add vector: " + std::string(e.what()));
                }
                rebuildFailed = true;
                break;
            }
        }

        if (rebuildFailed) {
            if (logger_) {
                logger_->error("RAGMemory: Consolidation — index rebuild failed, rolling back");
            }
            // Откат: пересчитываем счётчики и маппинги из блоков,
            // которые остались на диске (metadata.json не менялся при ошибке).
            nextBlockId_ = 0;
            nextFaissId_ = 0;
            faissIdMap_.clear();
            idToIndex_.clear();

            for (size_t i = 0; i < blocks_.size(); ++i) {
                if (blocks_[i].deleted) continue;
                if (blocks_[i].id >= nextBlockId_) nextBlockId_ = blocks_[i].id + 1;
                if (blocks_[i].faissId >= nextFaissId_) nextFaissId_ = blocks_[i].faissId + 1;
                faissIdMap_[blocks_[i].faissId] = i;
                idToIndex_[blocks_[i].id] = i;
            }

            // Выходим из lock_guard перед вызовом load_faiss_index()
        } // lock_guard снимается здесь

        if (rebuildFailed) {
            // Загружаем FAISS-индекс с диска (вне блокировки)
            consolidationRunning_.store(false);
            load_faiss_index();
            blocksSinceConsolidation_.store(0);
            return;
        }

        // --- Атомарная замена индекса ---
        faissIndexPtr_ = std::move(newIndex);
        nextFaissId_ = newFaissId;

        // --- Stage 7: Сохранение состояния ---
        save_metadata();
        save_faiss_index();

        blocksSinceConsolidation_.store(0);
    }

    if (logger_) {
        size_t activeCount = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            activeCount = idToIndex_.size();
        }
        logger_->info("RAGMemory: Consolidation complete — " +
                      std::to_string(activeCount) + " active blocks remaining");
    }
}

// ======================== Утилиты ========================

void RAGMemory::load() {
    std::lock_guard<std::mutex> lock(mutex_);
    load_metadata();
}

void RAGMemory::save() {
    std::lock_guard<std::mutex> lock(mutex_);
    save_metadata();
    save_faiss_index();
}

size_t RAGMemory::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    // Возвращаем количество активных (неудалённых) блоков
    return idToIndex_.size();
}

void RAGMemory::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    blocks_.clear();
    faissIdMap_.clear();
    idToIndex_.clear();
    nextBlockId_ = 1;
    nextFaissId_ = 0;

    // Пересоздаём пустой индекс с той же размерностью
    if (embedding_dim_ > 0) {
        faiss::IndexFlatIP* flatPtr = new faiss::IndexFlatIP(embedding_dim_);
        faissIndexPtr_ = std::make_unique<faiss::IndexIDMap>(flatPtr);
    }

    // Удаляем файлы с диска
    fs::remove(metadata_file_path());
    fs::remove(faiss_index_file_path());

    if (logger_) {
        logger_->info("RAGMemory: All blocks cleared, files removed");
    }
}

std::string keep_last_n_utf8(const std::string& str, size_t n) {
    if (n == 0 || str.empty()) return {};
    size_t bytes = str.size();
    size_t found = 0;
    for (size_t i = bytes; i > 0; ) {
        --i;
        unsigned char c = static_cast<unsigned char>(str[i]);
        // Если байт НЕ является continuation‑байтом (т.е. (c & 0xC0) != 0x80),
        // то это начало UTF‑8 символа.
        if ((c & 0xC0) != 0x80) {
            ++found;
            if (found == n) {
                // Нашли начало n‑го символа с конца – обрезаем с этой позиции
                return str.substr(i);
            }
        }
    }
    // Символов меньше n – возвращаем всю строку
    return str;
}

} // namespace core
