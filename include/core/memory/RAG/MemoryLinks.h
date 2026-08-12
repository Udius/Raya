#pragma once

#include "core/memory/RAG/MemoryTypes.h"

namespace memory {

// Связь записи памяти с сущностью.
struct MemoryEntityLink {
    MemoryId memoryId;
    EntityId entityId;
    EntityRole role;
};

// Связь между двумя записями памяти.
class MemoryLink {
public:
    static MemoryResult<MemoryLink> create(const MemoryId& from,
                                          const MemoryId& to,
                                          MemoryLinkType type) {
        if (from == to) {
            return MemoryError{MemoryErrorCode::InvalidArgument,
                               "MemoryLink: from and to must not be equal (self-link)"};
        }
        return MemoryLink(from, to, type);
    }

    const MemoryId& from() const noexcept { return from_; }
    const MemoryId& to() const noexcept { return to_; }
    MemoryLinkType type() const noexcept { return type_; }

private:
    MemoryLink(const MemoryId& from, const MemoryId& to, MemoryLinkType type)
        : from_(from), to_(to), type_(type) {}

    MemoryId from_;
    MemoryId to_;
    MemoryLinkType type_;
};

} // namespace memory
