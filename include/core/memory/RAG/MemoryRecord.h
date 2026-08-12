#pragma once

#include "core/memory/RAG/MemoryTypes.h"

#include <cstdint>
#include <string>

namespace memory {

class MemoryRecord {
public:
    // ------------------------------------------------------------------
    // Фабричный метод создания. status инициализируется как Active.
    //
    // Принимает text/attributesJson по значению, чтобы избежать
    // исключений из std::string::empty() при передаче rvalue.
    // MemoryId и EntityId создаются внутри и обёрнуты в try/catch,
    // поэтому пустые значения возвращают MemoryResult с ошибкой,
    // а не бросают std::invalid_argument.
    // ------------------------------------------------------------------
    static MemoryResult<MemoryRecord> create(
        std::string id,
        MemoryKind kind,
        MemoryOrigin origin,
        std::string text,
        float confidence,
        float importance,
        Sensitivity sensitivity,
        Visibility visibility,
        std::string owner_id,
        MemoryTimestamp createdAt,
        MemoryTimestamp updatedAt,
        MemoryTimestamp observedAt,
        std::optional<TemporalScope> temporalScope,
        std::string attributesJson,
        std::uint32_t schemaVersion);

    // ------------------------------------------------------------------
    // Восстановление записи из хранилища с произвольным статусом.
    // В отличие от create(), не валидирует text/confidence/importance,
    // так как данные уже прошли валидацию при первоначальном сохранении.
    //
    // Принимает id/owner_id по значению (std::string), чтобы избежать
    // исключений из конструктора Identifier — ошибки обрабатываются
    // аналогично create().
    // ------------------------------------------------------------------
    static MemoryRecord reconstitute(
        std::string id,
        MemoryKind kind,
        MemoryOrigin origin,
        MemoryStatus status,
        std::string text,
        float confidence,
        float importance,
        Sensitivity sensitivity,
        Visibility visibility,
        std::string owner_id,
        MemoryTimestamp createdAt,
        MemoryTimestamp updatedAt,
        MemoryTimestamp observedAt,
        std::optional<TemporalScope> temporalScope,
        std::string attributesJson,
        std::uint32_t schemaVersion);

    // ------------------------------------------------------------------
    // Доступ только для чтения ко всем полям.
    // ------------------------------------------------------------------
    const MemoryId& id() const noexcept { return id_; }
    MemoryKind kind() const noexcept { return kind_; }
    MemoryOrigin origin() const noexcept { return origin_; }
    MemoryStatus status() const noexcept { return status_; }
    const std::string& text() const noexcept { return text_; }
    float confidence() const noexcept { return confidence_; }
    float importance() const noexcept { return importance_; }
    Sensitivity sensitivity() const noexcept { return sensitivity_; }
    MemoryTimestamp createdAt() const noexcept { return createdAt_; }
    MemoryTimestamp updatedAt() const noexcept { return updatedAt_; }
    const std::optional<TemporalScope>& temporalScope() const noexcept {
        return temporalScope_;
    }
    const std::string& attributesJson() const noexcept { return attributesJson_; }
    std::uint32_t schemaVersion() const noexcept { return schemaVersion_; }
    Visibility visibility() const noexcept { return visibility_; }
    const EntityId& owner_id() const noexcept { return owner_id_; }
    MemoryTimestamp observed_at() const noexcept { return observedAt_; }

    // ------------------------------------------------------------------
    // Доменные операции изменения статуса.
    // ------------------------------------------------------------------
    MemoryResult<void> markSuperseded(MemoryTimestamp updatedAt);
    MemoryResult<void> retract(MemoryTimestamp updatedAt);
    MemoryResult<void> archive(MemoryTimestamp updatedAt);

private:
    MemoryRecord(const MemoryId& id,
                 MemoryKind kind,
                 MemoryOrigin origin,
                 MemoryStatus status,
                 const std::string& text,
                 float confidence,
                 float importance,
                 Sensitivity sensitivity,
                 Visibility visibility,
                 const EntityId& owner_id,
                 MemoryTimestamp createdAt,
                 MemoryTimestamp updatedAt,
                 MemoryTimestamp observedAt,
                 std::optional<TemporalScope> temporalScope,
                 const std::string& attributesJson,
                 std::uint32_t schemaVersion);

    MemoryResult<void> transitionTo(MemoryStatus target, MemoryTimestamp updatedAt);

    MemoryId id_;               // Уникальный идентификатор записи (UUID v4)
    MemoryKind kind_;           // Тип памяти (Fact, Event, Preference, Relationship и т.д.)
    MemoryOrigin origin_;       // Источник появления (UserStatement, DirectObservation, ModelInference)
    MemoryStatus status_;       // Текущий статус (Active, Superseded, Retracted, Archived)
    std::string text_;          // Текстовое содержание воспоминания
    float confidence_;          // Уверенность в достоверности (0.0–1.0)
    float importance_;          // Важность для будущих разговоров (0.0–1.0)
    MemoryTimestamp createdAt_; // Временная метка создания записи (ms since epoch)
    MemoryTimestamp updatedAt_; // Временная метка последнего обновления (ms since epoch)
    MemoryTimestamp observedAt_; // Время фиксации/наблюдения факта (ms since epoch)
    std::optional<TemporalScope> temporalScope_; // Временные границы события (start/end/precision)
    Sensitivity sensitivity_;   // Уровень конфиденциальности (Ordinary, Personal, Confidential)
    Visibility visibility_;     // Политика видимости (OwnerOnly, SharedKnowledge, RayaOnly)
    EntityId owner_id_;         // ID владельца записи (chat_id пользователя)
    std::uint32_t schemaVersion_; // Версия схемы базы данных на момент создания
    std::string attributesJson_; // Дополнительные атрибуты в формате JSON
};

} // namespace memory
