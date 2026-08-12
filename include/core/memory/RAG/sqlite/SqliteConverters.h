#pragma once

#include "core/memory/RAG/MemoryTypes.h"

#include <sqlite3.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <cstring>

namespace memory::sqlite {

// ---------------------------------------------------------------------------
// Timestamp conversion: Unix time in milliseconds UTC (int64).
// ---------------------------------------------------------------------------

inline std::int64_t timestampToMs(memory::MemoryTimestamp tp) {
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        tp.time_since_epoch()).count();
    return static_cast<std::int64_t>(ms);
}

inline memory::MemoryTimestamp msToTimestamp(std::int64_t ms) {
    return memory::MemoryTimestamp(
        std::chrono::milliseconds(ms));
}

// ---------------------------------------------------------------------------
// Enum <-> text conversion (stable textual representation).
// ---------------------------------------------------------------------------

// MemoryKind
inline const char* toString(memory::MemoryKind v) {
    switch (v) {
        case memory::MemoryKind::Unknown:      return "Unknown";
        case memory::MemoryKind::Fact:         return "Fact";
        case memory::MemoryKind::Event:        return "Event";
        case memory::MemoryKind::Preference:   return "Preference";
        case memory::MemoryKind::Relationship: return "Relationship";
        case memory::MemoryKind::Experience:   return "Experience";
        case memory::MemoryKind::Summary:      return "Summary";
        case memory::MemoryKind::Hypothesis:   return "Hypothesis";
        case memory::MemoryKind::Decision:     return "Decision";
    }
    return "Unknown";
}

inline std::optional<memory::MemoryKind> parseMemoryKind(const char* s) {
    if (!s) return std::nullopt;
    std::string str(s);
    if (str == "Unknown")      return memory::MemoryKind::Unknown;
    if (str == "Fact")         return memory::MemoryKind::Fact;
    if (str == "Event")        return memory::MemoryKind::Event;
    if (str == "Preference")   return memory::MemoryKind::Preference;
    if (str == "Relationship") return memory::MemoryKind::Relationship;
    if (str == "Experience")   return memory::MemoryKind::Experience;
    if (str == "Summary")      return memory::MemoryKind::Summary;
    if (str == "Hypothesis")   return memory::MemoryKind::Hypothesis;
    if (str == "Decision")     return memory::MemoryKind::Decision;
    return std::nullopt;
}

// MemoryOrigin
inline const char* toString(memory::MemoryOrigin v) {
    switch (v) {
        case memory::MemoryOrigin::UserStatement:       return "UserStatement";
        case memory::MemoryOrigin::DirectObservation:   return "DirectObservation";
        case memory::MemoryOrigin::ModelInference:      return "ModelInference";
        case memory::MemoryOrigin::Imported:            return "Imported";
        case memory::MemoryOrigin::SystemGenerated:     return "SystemGenerated";
    }
    return "UserStatement";
}

inline std::optional<memory::MemoryOrigin> parseMemoryOrigin(const char* s) {
    if (!s) return std::nullopt;
    std::string str(s);
    if (str == "UserStatement")       return memory::MemoryOrigin::UserStatement;
    if (str == "DirectObservation")   return memory::MemoryOrigin::DirectObservation;
    if (str == "ModelInference")      return memory::MemoryOrigin::ModelInference;
    if (str == "Imported")            return memory::MemoryOrigin::Imported;
    if (str == "SystemGenerated")     return memory::MemoryOrigin::SystemGenerated;
    return std::nullopt;
}

// MemoryStatus
inline const char* toString(memory::MemoryStatus v) {
    switch (v) {
        case memory::MemoryStatus::Active:     return "Active";
        case memory::MemoryStatus::Superseded: return "Superseded";
        case memory::MemoryStatus::Retracted:  return "Retracted";
        case memory::MemoryStatus::Archived:   return "Archived";
    }
    return "Active";
}

inline std::optional<memory::MemoryStatus> parseMemoryStatus(const char* s) {
    if (!s) return std::nullopt;
    std::string str(s);
    if (str == "Active")     return memory::MemoryStatus::Active;
    if (str == "Superseded") return memory::MemoryStatus::Superseded;
    if (str == "Retracted")  return memory::MemoryStatus::Retracted;
    if (str == "Archived")   return memory::MemoryStatus::Archived;
    return std::nullopt;
}

// Sensitivity
inline const char* toString(memory::Sensitivity v) {
    switch (v) {
        case memory::Sensitivity::Ordinary:      return "Ordinary";
        case memory::Sensitivity::Personal:      return "Personal";
        case memory::Sensitivity::Confidential:  return "Confidential";
    }
    return "Ordinary";
}

inline std::optional<memory::Sensitivity> parseSensitivity(const char* s) {
    if (!s) return std::nullopt;
    std::string str(s);
    if (str == "Ordinary")     return memory::Sensitivity::Ordinary;
    if (str == "Personal")     return memory::Sensitivity::Personal;
    if (str == "Confidential") return memory::Sensitivity::Confidential;
    return std::nullopt;
}

// Visibility
inline const char* toString(memory::Visibility v) {
    switch (v) {
        case memory::Visibility::OwnerOnly:      return "OwnerOnly";
        case memory::Visibility::SharedKnowledge: return "SharedKnowledge";
        case memory::Visibility::RayaOnly:       return "RayaOnly";
    }
    return "OwnerOnly";
}

inline std::optional<memory::Visibility> parseVisibility(const char* s) {
    if (!s) return std::nullopt;
    std::string str(s);
    if (str == "OwnerOnly")       return memory::Visibility::OwnerOnly;
    if (str == "SharedKnowledge") return memory::Visibility::SharedKnowledge;
    if (str == "RayaOnly")        return memory::Visibility::RayaOnly;
    return std::nullopt;
}

// EvidenceType
inline const char* toString(memory::EvidenceType v) {
    switch (v) {
        case memory::EvidenceType::Message:           return "Message";
        case memory::EvidenceType::Observation:       return "Observation";
        case memory::EvidenceType::ImportedDocument:  return "ImportedDocument";
        case memory::EvidenceType::ModelDerivation:   return "ModelDerivation";
        case memory::EvidenceType::SystemEvent:       return "SystemEvent";
    }
    return "Message";
}

inline std::optional<memory::EvidenceType> parseEvidenceType(const char* s) {
    if (!s) return std::nullopt;
    std::string str(s);
    if (str == "Message")          return memory::EvidenceType::Message;
    if (str == "Observation")      return memory::EvidenceType::Observation;
    if (str == "ImportedDocument") return memory::EvidenceType::ImportedDocument;
    if (str == "ModelDerivation")  return memory::EvidenceType::ModelDerivation;
    if (str == "SystemEvent")      return memory::EvidenceType::SystemEvent;
    return std::nullopt;
}

// EntityRole
inline const char* toString(memory::EntityRole v) {
    switch (v) {
        case memory::EntityRole::Subject:     return "Subject";
        case memory::EntityRole::Object:      return "Object";
        case memory::EntityRole::Participant: return "Participant";
        case memory::EntityRole::Location:    return "Location";
        case memory::EntityRole::Related:     return "Related";
    }
    return "Subject";
}

inline std::optional<memory::EntityRole> parseEntityRole(const char* s) {
    if (!s) return std::nullopt;
    std::string str(s);
    if (str == "Subject")     return memory::EntityRole::Subject;
    if (str == "Object")      return memory::EntityRole::Object;
    if (str == "Participant") return memory::EntityRole::Participant;
    if (str == "Location")    return memory::EntityRole::Location;
    if (str == "Related")     return memory::EntityRole::Related;
    return std::nullopt;
}

// MemoryLinkType
inline const char* toString(memory::MemoryLinkType v) {
    switch (v) {
        case memory::MemoryLinkType::BasedOn:    return "BasedOn";
        case memory::MemoryLinkType::Supports:   return "Supports";
        case memory::MemoryLinkType::Contradicts:return "Contradicts";
        case memory::MemoryLinkType::Supersedes: return "Supersedes";
        case memory::MemoryLinkType::Summarizes: return "Summarizes";
        case memory::MemoryLinkType::RelatedTo:  return "RelatedTo";
    }
    return "BasedOn";
}

inline std::optional<memory::MemoryLinkType> parseMemoryLinkType(const char* s) {
    if (!s) return std::nullopt;
    std::string str(s);
    if (str == "BasedOn")     return memory::MemoryLinkType::BasedOn;
    if (str == "Supports")    return memory::MemoryLinkType::Supports;
    if (str == "Contradicts") return memory::MemoryLinkType::Contradicts;
    if (str == "Supersedes")  return memory::MemoryLinkType::Supersedes;
    if (str == "Summarizes")  return memory::MemoryLinkType::Summarizes;
    if (str == "RelatedTo")   return memory::MemoryLinkType::RelatedTo;
    return std::nullopt;
}

// TimePrecision
inline const char* toString(memory::TimePrecision v) {
    switch (v) {
        case memory::TimePrecision::Exact:       return "Exact";
        case memory::TimePrecision::Day:         return "Day";
        case memory::TimePrecision::Month:       return "Month";
        case memory::TimePrecision::Year:        return "Year";
        case memory::TimePrecision::Approximate: return "Approximate";
        case memory::TimePrecision::Unknown:     return "Unknown";
    }
    return "Unknown";
}

inline std::optional<memory::TimePrecision> parseTimePrecision(const char* s) {
    if (!s) return std::nullopt;
    std::string str(s);
    if (str == "Exact")       return memory::TimePrecision::Exact;
    if (str == "Day")         return memory::TimePrecision::Day;
    if (str == "Month")       return memory::TimePrecision::Month;
    if (str == "Year")        return memory::TimePrecision::Year;
    if (str == "Approximate") return memory::TimePrecision::Approximate;
    if (str == "Unknown")     return memory::TimePrecision::Unknown;
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Helper: bind text from an identifier or string.
// ---------------------------------------------------------------------------

inline void bindText(sqlite3_stmt* stmt, int index, const std::string& s) {
    sqlite3_bind_text(stmt, index, s.c_str(),
                      static_cast<int>(s.size()), SQLITE_TRANSIENT);
}

inline void bindNullableText(sqlite3_stmt* stmt, int index,
                             const std::optional<std::string>& s) {
    if (s) {
        sqlite3_bind_text(stmt, index, s->c_str(),
                          static_cast<int>(s->size()), SQLITE_TRANSIENT);
    } else {
        sqlite3_bind_null(stmt, index);
    }
}

inline void bindNullableInt64(sqlite3_stmt* stmt, int index,
                              std::optional<std::int64_t> v) {
    if (v) {
        sqlite3_bind_int64(stmt, index, *v);
    } else {
        sqlite3_bind_null(stmt, index);
    }
}

inline std::optional<std::string> columnNullableText(sqlite3_stmt* stmt, int col) {
    if (sqlite3_column_type(stmt, col) == SQLITE_NULL) {
        return std::nullopt;
    }
    const unsigned char* text = sqlite3_column_text(stmt, col);
    if (!text) return std::nullopt;
    return std::string(reinterpret_cast<const char*>(text));
}

inline std::optional<std::int64_t> columnNullableInt64(sqlite3_stmt* stmt, int col) {
    if (sqlite3_column_type(stmt, col) == SQLITE_NULL) {
        return std::nullopt;
    }
    return sqlite3_column_int64(stmt, col);
}


// ---------------------------------------------------------------------------
// BLOB helpers for embedding vectors (fixed size: 3072 floats = 12288 bytes).
// ---------------------------------------------------------------------------

inline void bindBlob(sqlite3_stmt* stmt, int index,
                     const std::vector<float>& blob) {
    if (!blob.empty()) {
        sqlite3_bind_blob(stmt, index, 
                          reinterpret_cast<const unsigned char*>(blob.data()),
                          static_cast<int>(blob.size() * sizeof(float)),
                          SQLITE_TRANSIENT);
    }
}

inline std::optional<std::vector<float>> columnBlobVector(sqlite3_stmt* stmt, int col) {
    const void* data = sqlite3_column_blob(stmt, col);
    int bytes = sqlite3_column_bytes(stmt, col);
    if (data == nullptr || bytes == 0) {
        return std::nullopt;
    }
    std::vector<float> result;
    result.resize(bytes / sizeof(float));
    std::memcpy(result.data(), data, bytes);
    return result;
}
} // namespace memory::sqlite
