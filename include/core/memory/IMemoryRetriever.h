#pragma once

#include "core/memory/MemoryTypes.h"
#include "core/memory/MemoryRecord.h"

#include <string>
#include <vector>

namespace memory {

// A single item returned from memory retrieval.
// Contains only the data needed for LLM context — no internal IDs or
// infrastructure details.
struct MemoryContextItem {
    std::string text;
    float confidence;
    float importance;
    MemoryKind kind;
    Sensitivity sensitivity;
};

// The result of a retrieval operation.
struct MemoryContext {
    std::vector<MemoryContextItem> items;
    bool truncated = false; // true if results were limited by budget
};

// Abstract interface for read-only memory retrieval.
//
// The implementation must:
// - return only Active memories
// - not perform any writes
// - be safe for repeated calls within the same connection
//
// This interface deliberately avoids any SQLite or repository types.
class IMemoryRetriever {
public:
    virtual ~IMemoryRetriever() = default;

    // Retrieve relevant memories for the given user query.
    //
    // Parameters:
    //   userQuery       — the current user message text
    //   maxResults      — maximum number of records to return
    //   maxContextChars — maximum total characters of context text
    //
    // Returns:
    //   MemoryContext with matching items, or MemoryError on failure.
    virtual MemoryResult<MemoryContext> retrieve(
        const std::string& userQuery,
        int maxResults,
        int maxContextChars) = 0;
};

// A null/disabled implementation that always returns empty results.
class NullMemoryRetriever : public IMemoryRetriever {
public:
    MemoryResult<MemoryContext> retrieve(
        const std::string&,
        int,
        int) override
    {
        return MemoryContext{};
    }
};

} // namespace memory