#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace memory::sqlite {

// A single migration definition.
struct Migration {
    int version;
    std::string name;
    std::string sql;
};

// Returns the ordered list of all known migrations.
// The list is deterministic and append-only: new migrations are added
// at the end with increasing version numbers.
const std::vector<Migration>& registeredMigrations();

} // namespace memory::sqlite
