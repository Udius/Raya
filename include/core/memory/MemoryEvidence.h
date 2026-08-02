#pragma once

#include "core/memory/MemoryTypes.h"

#include <optional>
#include <string>

namespace memory {

// Источник, на основании которого появилась запись памяти.
struct MemoryEvidence {
    EvidenceId id;
    MemoryId memoryId;
    EvidenceType type;
    ExternalRef sourceRef;
    std::optional<std::string> excerpt;
    MemoryTimestamp createdAt;
};

} // namespace memory
