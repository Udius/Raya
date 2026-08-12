#pragma once

#include "core/memory/RAG/sqlite/SqliteDatabase.h"

#include <string>

namespace memory::sqlite {

// Result of running migrations.
struct MigrationResult {
    bool ok = false;
    std::string errorMessage;
    int appliedVersion = 0; // highest version after migration
};

// Applies all pending migrations to the database.
// - Creates schema_migrations table if it does not exist (done in migration 001).
// - Each migration runs in a transaction.
// - If the database has a newer version than the latest known migration,
//   returns an error.
// - Safe to call repeatedly on an up-to-date database.
MigrationResult runMigrations(Database& db);

} // namespace memory::sqlite
