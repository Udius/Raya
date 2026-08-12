#pragma once

#include "core/memory/RAG/RetrievalResult.h"

#include <string>

namespace memory {

// Abstract interface for read-only memory retrieval.
//
// The implementation must:
// - apply access control: only OwnerOnly(owner_id=user_id) and
//   SharedKnowledge records are returned. RayaOnly is excluded.
// - not perform any writes
// - be safe for repeated calls within the same connection
//
// No additional filtering by type, time, confidence, or ranking is applied —
// all such decisions are left to the calling orchestrator.
class IMemoryRetriever {
public:
    virtual ~IMemoryRetriever() = default;

    // Retrieve all accessible memory records matching the query.
    //
    // Parameters:
    //   query     — the search query text (may be processed through FTS
    //               and/or embedding channels).
    //   user_id   — the internal identifier of the subject requesting
    //               retrieval. Used for access control.
    //
    // Returns:
    //   RetrievalResult with candidates, mode, and debug_info.
    //   Never throws — infrastructure errors degrade gracefully.
    virtual MemoryResult<RetrievalResult> retrieve(
        const std::string& query,
        const EntityId& user_id) = 0;
};

} // namespace memory
