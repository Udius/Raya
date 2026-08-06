#pragma once

#include <sqlite3.h>

#include <memory>
#include <string>

namespace memory::sqlite {

// RAII owner of a sqlite3 connection.
// Non-copyable, movable.
class Database {
public:
    Database() = default;

    // Opens or creates the database at the given path.
    // Throws std::runtime_error on failure.
    explicit Database(const std::string& path);

    // Opens an in-memory database (:memory:).
    static Database inMemory();

    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    Database(Database&& other) noexcept;
    Database& operator=(Database&& other) noexcept;

    // Access the raw handle. The Database retains ownership.
    sqlite3* raw() const noexcept { return db_.get(); }

    // Execute a raw SQL string without parameters. Used for pragmas and DDL.
    // Returns an error message on failure, or empty string on success.
    std::string exec(const std::string& sql) const;

    // Returns the last error message from SQLite.
    std::string lastError() const;

    // Returns the SQLite error code from the last operation.
    int lastErrorCode() const;

    // Begin / commit / rollback a transaction.
    bool beginTransaction() const;
    bool commitTransaction() const;
    bool rollbackTransaction() const;

    // Invalidate SQLite's internal schema cache and reset all cached
    // prepared statements. Must be called after DDL migrations that
    // recreate tables (e.g. ALTER TABLE ... RENAME + CREATE TABLE)
    // so that subsequent prepare_v2 calls re-read the schema.
    // Also resets the PRAGMA foreign_keys cache.
    void invalidateSchemaCache();

private:
    struct Deleter {
        void operator()(sqlite3* db) const {
            if (db) sqlite3_close(db);
        }
    };

    std::unique_ptr<sqlite3, Deleter> db_;

    void openInternal(const std::string& path);
    void configurePragmas();
};

} // namespace memory::sqlite
