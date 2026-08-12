#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace memory {

// ---------------------------------------------------------------------------
// Идентификаторы — типизированные обёртки над непустой std::string.
// ---------------------------------------------------------------------------

template <typename Tag>
class Identifier {
public:
    explicit Identifier(std::string value) : value_(std::move(value)) {
        if (value_.empty()) {
            throw std::invalid_argument("Identifier: value must not be empty");
        }
    }

    const std::string& value() const noexcept { return value_; }

    bool operator==(const Identifier& other) const noexcept {
        return value_ == other.value_;
    }
    bool operator!=(const Identifier& other) const noexcept {
        return value_ != other.value_;
    }

private:
    std::string value_;
};

struct MemoryIdTag {};
struct EvidenceIdTag {};
struct EntityIdTag {};
struct ExternalRefTag {};

using MemoryId    = Identifier<MemoryIdTag>;
using EvidenceId  = Identifier<EvidenceIdTag>;
using EntityId    = Identifier<EntityIdTag>;
using ExternalRef = Identifier<ExternalRefTag>;

// ---------------------------------------------------------------------------
// Перечисления предметной области.
// ---------------------------------------------------------------------------

enum class MemoryKind {
    Unknown,
    Fact,
    Event,
    Preference,
    Relationship,
    Experience,
    Summary,
    Hypothesis,
    Decision
};

enum class MemoryOrigin {
    UserStatement,
    DirectObservation,
    ModelInference,
    Imported,
    SystemGenerated
};

enum class MemoryStatus {
    Active,
    Superseded,
    Retracted,
    Archived
};

enum class Sensitivity {
    Ordinary,
    Personal,
    Confidential
};

enum class Visibility {
    OwnerOnly,
    SharedKnowledge,
    RayaOnly
};

enum class EvidenceType {
    Message,
    Observation,
    ImportedDocument,
    ModelDerivation,
    SystemEvent
};

enum class EntityRole {
    Subject,
    Object,
    Participant,
    Location,
    Related
};

enum class MemoryLinkType {
    BasedOn,
    Supports,
    Contradicts,
    Supersedes,
    Summarizes,
    RelatedTo
};

enum class TimePrecision {
    Exact,
    Day,
    Month,
    Year,
    Approximate,
    Unknown
};

// ---------------------------------------------------------------------------
// Время.
// ---------------------------------------------------------------------------

using MemoryTimestamp = std::chrono::system_clock::time_point;

struct TemporalScope {
    std::optional<MemoryTimestamp> start;
    std::optional<MemoryTimestamp> end;
    TimePrecision precision = TimePrecision::Unknown;
};

// ---------------------------------------------------------------------------
// Ошибки и результат операций.
// ---------------------------------------------------------------------------

enum class MemoryErrorCode {
    InvalidArgument,
    NotFound,
    InvalidStatusTransition,
    RepositoryFailure,
    Conflict
};

struct MemoryError {
    MemoryErrorCode code;
    std::string message;
};

template <typename T>
class MemoryResult {
public:
    MemoryResult(T value) : value_(std::move(value)) {}
    MemoryResult(MemoryError error) : error_(std::move(error)) {}

    bool ok() const noexcept { return value_.has_value(); }
    explicit operator bool() const noexcept { return ok(); }

    const T& value() const { return *value_; }
    T& value() { return *value_; }
    const MemoryError& error() const { return *error_; }

private:
    std::optional<T> value_;
    std::optional<MemoryError> error_;
};

// Специализация для операций без возвращаемого значения.
template <>
class MemoryResult<void> {
public:
    MemoryResult() : ok_(true) {}
    MemoryResult(MemoryError error) : error_(std::move(error)), ok_(false) {}

    bool ok() const noexcept { return ok_; }
    explicit operator bool() const noexcept { return ok_; }

    const MemoryError& error() const { return *error_; }

private:
    std::optional<MemoryError> error_;
    bool ok_;
};

// ---------------------------------------------------------------------------
// Transaction runner — injected into MemoryFacade for atomic composite ops.
// ---------------------------------------------------------------------------

using TransactionCallback = std::function<MemoryResult<void>()>;
using TransactionRunner = std::function<MemoryResult<void>(TransactionCallback)>;

} // namespace memory
