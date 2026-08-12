#include "core/memory/RAG/sqlite/SqliteDatabase.h"

#include <stdexcept>
#include <vector>

namespace memory::sqlite {

Database::Database(const std::string& path) {
    openInternal(path);
    configurePragmas();
}

Database Database::inMemory() {
    Database db;
    db.openInternal(":memory:");
    db.configurePragmas();
    return db;
}

Database::~Database() = default;

Database::Database(Database&& other) noexcept
    : db_(std::move(other.db_)) {}

Database& Database::operator=(Database&& other) noexcept {
    if (this != &other) {
        db_ = std::move(other.db_);
    }
    return *this;
}

void Database::openInternal(const std::string& path) {
    sqlite3* handle = nullptr;
    int rc = sqlite3_open(path.c_str(), &handle);
    if (rc != SQLITE_OK) {
        std::string msg = handle ? sqlite3_errmsg(handle) : "unknown error";
        if (handle) sqlite3_close(handle);
        throw std::runtime_error(
            "Database: failed to open '" + path + "': " + msg);
    }
    db_.reset(handle);
}

void Database::configurePragmas() {
    // Enable foreign key enforcement.
    exec("PRAGMA foreign_keys = ON;");

    // Set a reasonable busy timeout (5 seconds) for future concurrent access.
    exec("PRAGMA busy_timeout = 5000;");

    // Enable WAL for file-based databases.
    // For in-memory databases WAL is a no-op / harmless.
    exec("PRAGMA journal_mode = WAL;");
}

std::string Database::exec(const std::string& sql) const {
    if (!db_) return "database is not open";
    char* errMsg = nullptr;
    int rc = sqlite3_exec(db_.get(), sql.c_str(), nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        std::string msg = errMsg ? errMsg : "unknown error";
        if (errMsg) sqlite3_free(errMsg);
        return msg;
    }
    return {};
}

std::string Database::lastError() const {
    if (!db_) return "database is not open";
    return sqlite3_errmsg(db_.get());
}

int Database::lastErrorCode() const {
    if (!db_) return SQLITE_ERROR;
    return sqlite3_errcode(db_.get());
}

bool Database::beginTransaction() const {
    return exec("BEGIN TRANSACTION;").empty();
}

bool Database::commitTransaction() const {
    return exec("COMMIT;").empty();
}

bool Database::rollbackTransaction() const {
    return exec("ROLLBACK;").empty();
}

void Database::invalidateSchemaCache() {
    // SQLite caches compiled statements and schema information on the
    // connection. After DDL that recreates tables (rename + create),
    // the cache may still reference the old table names/rowids.
    //
    // Strategy:
    //   1. PRAGMA optimize — updates the schema cache and statistics.
    //   2. SELECT 0 FROM <table> LIMIT 0 — forces re-read of each table's
    //      schema, invalidating any cached prepared statements that
    //      reference the old schema. This is more effective than
    //      PRAGMA table_info because it actually executes a statement
    //      against the table.
    //   3. sqlite3_db_release_memory — frees memory from closed statements.

    static const std::vector<std::string> tableNames = {
        "memory_records",
        "memory_links",
        "memory_entity_links",
        "memory_evidence",
        "schema_migrations",
        "memory_embeddings"
    };

    for (const auto& tbl : tableNames) {
        exec("SELECT 0 FROM " + tbl + " LIMIT 0;");
    }

    // Release memory from closed statements to ensure clean schema cache.
    sqlite3_db_release_memory(db_.get());
}

} // namespace memory::sqlite
