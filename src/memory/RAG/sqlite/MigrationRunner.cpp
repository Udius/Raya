#include "core/memory/RAG/sqlite/MigrationRunner.h"

#include "core/memory/RAG/sqlite/Migrations.h"
#include "core/memory/RAG/sqlite/SqliteStatement.h"

#include <sqlite3.h>

#include <chrono>

namespace memory::sqlite {

namespace {

// Returns the highest applied migration version, or 0 if none applied.
// Returns -1 on error.
int getAppliedVersion(Database& db) {
    // Check if schema_migrations exists.
    Statement stmt;
    sqlite3_stmt* raw = nullptr;
    int rc = sqlite3_prepare_v2(db.raw(),
        "SELECT EXISTS(SELECT 1 FROM sqlite_master WHERE type='table' "
        "AND name='schema_migrations');",
        -1, &raw, nullptr);
    if (rc != SQLITE_OK) return -1;
    stmt = Statement(raw);

    rc = sqlite3_step(stmt.raw());
    if (rc != SQLITE_ROW) return -1;
    bool exists = sqlite3_column_int(stmt.raw(), 0) != 0;
    stmt.reset();

    if (!exists) return 0;

    rc = sqlite3_prepare_v2(db.raw(),
        "SELECT COALESCE(MAX(version), 0) FROM schema_migrations;",
        -1, &raw, nullptr);
    if (rc != SQLITE_OK) return -1;
    stmt = Statement(raw);

    rc = sqlite3_step(stmt.raw());
    if (rc != SQLITE_ROW) return -1;
    int version = sqlite3_column_int(stmt.raw(), 0);
    return version;
}

} // namespace

MigrationResult runMigrations(Database& db) {
    MigrationResult result;

    const auto& migrations = registeredMigrations();
    int latestKnown = migrations.empty() ? 0 : migrations.back().version;

    int applied = getAppliedVersion(db);
    if (applied < 0) {
        result.errorMessage = "MigrationRunner: failed to read applied version: "
                              + db.lastError();
        return result;
    }

    // Database is newer than what we support.
    if (applied > latestKnown) {
        result.errorMessage =
            "MigrationRunner: database schema version "
            + std::to_string(applied)
            + " is newer than supported version "
            + std::to_string(latestKnown);
        return result;
    }

    // Apply pending migrations.
    for (const auto& m : migrations) {
        if (m.version <= applied) continue;

        if (!db.beginTransaction()) {
            result.errorMessage =
                "MigrationRunner: failed to begin transaction for migration "
                + std::to_string(m.version) + ": " + db.lastError();
            return result;
        }

        // Execute migration SQL.
        std::string err = db.exec(m.sql);
        if (!err.empty()) {
            db.rollbackTransaction();
            result.errorMessage =
                "MigrationRunner: migration " + std::to_string(m.version)
                + " (" + m.name + ") failed: " + err;
            return result;
        }

        // Record the migration.
        sqlite3_stmt* raw = nullptr;
        int rc = sqlite3_prepare_v2(db.raw(),
            "INSERT INTO schema_migrations (version, name, applied_at) "
            "VALUES (?, ?, ?);",
            -1, &raw, nullptr);
        if (rc != SQLITE_OK) {
            db.rollbackTransaction();
            result.errorMessage =
                "MigrationRunner: failed to prepare migration record insert: "
                + db.lastError();
            return result;
        }
        Statement stmt(raw);

        auto now = std::chrono::system_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch()).count();

        sqlite3_bind_int(stmt.raw(), 1, m.version);
        sqlite3_bind_text(stmt.raw(), 2, m.name.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt.raw(), 3, static_cast<sqlite3_int64>(ms));

        rc = sqlite3_step(stmt.raw());
        if (rc != SQLITE_DONE) {
            db.rollbackTransaction();
            result.errorMessage =
                "MigrationRunner: failed to record migration "
                + std::to_string(m.version) + ": " + db.lastError();
            return result;
        }

        if (!db.commitTransaction()) {
            result.errorMessage =
                "MigrationRunner: failed to commit migration "
                + std::to_string(m.version) + ": " + db.lastError();
            return result;
        }

        // Invalidate SQLite's internal schema cache so that subsequent
        // prepared statements re-read the (possibly recreated) table
        // definitions. Critical for migrations that do RENAME + CREATE.
        db.invalidateSchemaCache();

        result.appliedVersion = m.version;
    }

    result.ok = true;
    result.appliedVersion = latestKnown;
    return result;
}

} // namespace memory::sqlite
