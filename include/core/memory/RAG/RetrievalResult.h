#pragma once

#include "core/memory/RAG/MemoryTypes.h"

#include <optional>
#include <string>
#include <vector>

namespace memory {

// Режим работы retrieval-движка.
enum class RetrievalMode {
    EmptyQuery,   // запрос пустой или только из пробелов
    Hybrid,       // оба канала (FTS + vector) дали результаты
    LexicalOnly,  // только FTS-канал
    SemanticOnly, // только векторный канал
    Unavailable   // оба канала недоступны (ошибка инфраструктуры)
};

// Служебная информация для логирования (содержимое записей не включается).
struct RetrievalDebugInfo {
    // Описание доступных каналов, например "fts5" или "fts5+vector".
    std::string channel_status;
    // Количество кандидатов, найденных лексическим каналом.
    int lexical_candidates = 0;
    // Количество кандидатов, найденных семантическим каналом.
    int semantic_candidates = 0;
    // Общее количество уникальных кандидатов после объединения.
    int total_merged = 0;
};

// Одна запись, возвращаемая retrieval-движком.
struct RetrievalCandidate {
    // Уникальный идентификатор записи.
    MemoryId id;
    // Текст воспоминания.
    std::string text;
    // Тип записи (на данном этапе MemoryKind::Unknown для всех новых записей).
    MemoryKind kind;
    // Время создания записи.
    MemoryTimestamp created_at;
    // Время наблюдения/фиксации.
    MemoryTimestamp observed_at;
    // Числовая важность (0..1).
    float importance;
    // Уверенность (0..1).
    float confidence;
    // Политика видимости.
    Visibility visibility;
    // ID владельца записи.
    EntityId owner_id;
    // BM25-подобный скор (null, если запись не найдена лексическим каналом).
    std::optional<double> lexical_score;
    // Косинусное сходство (null, если запись не найдена семантическим каналом).
    std::optional<double> semantic_score;
    // Дополнительные поля в формате JSON (на данном этапе пустая строка).
    std::string metadata;
};

// Полный результат retrieval-запроса.
struct RetrievalResult {
    // Уникальные кандидаты, отсортированные по убыванию релевантности.
    std::vector<RetrievalCandidate> candidates;
    // Режим работы (empty_query, hybrid, lexical_only, semantic_only, unavailable).
    RetrievalMode mode = RetrievalMode::Unavailable;
    // Служебная информация для логирования.
    RetrievalDebugInfo debug_info;
};

} // namespace memory
