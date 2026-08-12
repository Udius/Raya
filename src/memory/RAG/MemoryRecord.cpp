#include "core/memory/RAG/MemoryRecord.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <locale>
#include <optional>

namespace memory {

namespace {

std::string trim(const std::string& s) {
    auto isSpace = [](unsigned char c) { return std::isspace(c); };
    auto begin = s.begin();
    while (begin != s.end() && isSpace(static_cast<unsigned char>(*begin))) {
        ++begin;
    }
    auto end = s.end();
    while (end != begin && isSpace(static_cast<unsigned char>(*(end - 1)))) {
        --end;
    }
    return std::string(begin, end);
}

} // namespace

MemoryRecord::MemoryRecord(const MemoryId& id,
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
                           std::uint32_t schemaVersion)
    : id_(id)
    , kind_(kind)
    , origin_(origin)
    , status_(status)
    , text_(text)
    , confidence_(confidence)
    , importance_(importance)
    , sensitivity_(sensitivity)
    , visibility_(visibility)
    , owner_id_(owner_id)
    , createdAt_(createdAt)
    , updatedAt_(updatedAt)
    , observedAt_(observedAt)
    , temporalScope_(std::move(temporalScope))
    , attributesJson_(attributesJson)
    , schemaVersion_(schemaVersion) {}

MemoryResult<MemoryRecord> MemoryRecord::create(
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
    std::uint32_t schemaVersion) {

    // Validate id — catch std::invalid_argument from Identifier constructor.
    std::optional<MemoryId> memoryId;
    try {
        memoryId = MemoryId{id};
    } catch (const std::invalid_argument&) {
        return MemoryError{MemoryErrorCode::InvalidArgument,
                           "MemoryRecord::create: id must not be empty"};
    }

    // Validate owner_id — catch std::invalid_argument from Identifier constructor.
    std::optional<EntityId> ownerId;
    try {
        ownerId = EntityId{std::move(owner_id)};
    } catch (const std::invalid_argument&) {
        return MemoryError{MemoryErrorCode::InvalidArgument,
                           "MemoryRecord::create: owner_id must not be empty"};
    }

    const std::string trimmed = trim(text);
    if (trimmed.empty()) {
        return MemoryError{MemoryErrorCode::InvalidArgument,
                           "MemoryRecord::create: text must not be empty"};
    }

    if (!std::isfinite(confidence) || confidence < 0.0f || confidence > 1.0f) {
        return MemoryError{MemoryErrorCode::InvalidArgument,
                           "MemoryRecord::create: confidence must be a finite value in [0, 1]"};
    }

    if (!std::isfinite(importance) || importance < 0.0f || importance > 1.0f) {
        return MemoryError{MemoryErrorCode::InvalidArgument,
                           "MemoryRecord::create: importance must be a finite value in [0, 1]"};
    }

    if (schemaVersion == 0) {
        return MemoryError{MemoryErrorCode::InvalidArgument,
                           "MemoryRecord::create: schemaVersion must be greater than zero"};
    }

    if (createdAt > updatedAt) {
        return MemoryError{MemoryErrorCode::InvalidArgument,
                           "MemoryRecord::create: createdAt must not be later than updatedAt"};
    }

    if (observedAt > updatedAt) {
        return MemoryError{MemoryErrorCode::InvalidArgument,
                           "MemoryRecord::create: observedAt must not be later than updatedAt"};
    }

    if (temporalScope && temporalScope->start && temporalScope->end &&
        temporalScope->end < temporalScope->start) {
        return MemoryError{MemoryErrorCode::InvalidArgument,
                           "MemoryRecord::create: temporalScope end must not be earlier than start"};
    }

    return MemoryRecord(*memoryId, kind, origin, MemoryStatus::Active, trimmed, confidence,
                        importance, sensitivity, visibility, *ownerId, createdAt, updatedAt,
                        observedAt, std::move(temporalScope), std::move(attributesJson), schemaVersion);
}

MemoryRecord MemoryRecord::reconstitute(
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
    std::uint32_t schemaVersion) {

    // Validate id — catch std::invalid_argument from Identifier constructor.
    std::optional<MemoryId> memoryId;
    try {
        memoryId = MemoryId{id};
    } catch (const std::invalid_argument&) {
        // For reconstitute, we don't return an error — just use a placeholder.
        memoryId = MemoryId{"invalid"};
    }

    // Validate owner_id.
    std::optional<EntityId> ownerId;
    try {
        ownerId = EntityId{std::move(owner_id)};
    } catch (const std::invalid_argument&) {
        ownerId = EntityId{"invalid"};
    }

    return MemoryRecord(*memoryId, kind, origin, status, text, confidence, importance,
                        sensitivity, visibility, *ownerId, createdAt, updatedAt,
                        observedAt, std::move(temporalScope), std::move(attributesJson), schemaVersion);
}

MemoryResult<void> MemoryRecord::transitionTo(MemoryStatus target,
                                              MemoryTimestamp updatedAt) {
    // Идемпотентный повторный переход в тот же статус разрешён для любого статуса.
    // Это позволяет безопасно повторять операции без риска ошибки "invalid
    // status transition" при повторных вызовах с тем же timestamp.
    if (status_ == target) {
        if (updatedAt < updatedAt_) {
            return MemoryError{MemoryErrorCode::InvalidArgument,
                               "MemoryRecord: updatedAt must not be earlier than current updatedAt"};
        }
        updatedAt_ = updatedAt;
        return MemoryResult<void>{};
    }

    if (updatedAt < updatedAt_) {
        return MemoryError{MemoryErrorCode::InvalidArgument,
                           "MemoryRecord: updatedAt must not be earlier than current updatedAt"};
    }

    bool allowed = false;
    switch (status_) {
        case MemoryStatus::Active:
            allowed = (target == MemoryStatus::Active ||
                       target == MemoryStatus::Superseded ||
                       target == MemoryStatus::Retracted ||
                       target == MemoryStatus::Archived);
            break;
        case MemoryStatus::Superseded:
            allowed = (target == MemoryStatus::Archived);
            break;
        case MemoryStatus::Retracted:
            allowed = (target == MemoryStatus::Archived);
            break;
        case MemoryStatus::Archived:
            allowed = false;
            break;
    }

    if (!allowed) {
        return MemoryError{MemoryErrorCode::InvalidStatusTransition,
                           "MemoryRecord: invalid status transition"};
    }

    status_ = target;
    updatedAt_ = updatedAt;
    return MemoryResult<void>{};
}

MemoryResult<void> MemoryRecord::markSuperseded(MemoryTimestamp updatedAt) {
    return transitionTo(MemoryStatus::Superseded, updatedAt);
}

MemoryResult<void> MemoryRecord::retract(MemoryTimestamp updatedAt) {
    return transitionTo(MemoryStatus::Retracted, updatedAt);
}

MemoryResult<void> MemoryRecord::archive(MemoryTimestamp updatedAt) {
    return transitionTo(MemoryStatus::Archived, updatedAt);
}

} // namespace memory
