#pragma once

#include "core/memory/RAG/MemoryTypes.h"
#include "core/memory/RAG/sqlite/SqliteDatabase.h"

#include <utility>

namespace memory::sqlite {

// RAII guard for a SQLite transaction.
//
// Begins a transaction on construction (throws std::runtime_error if BEGIN
// fails). On destruction, if the transaction has not been committed or rolled
// back explicitly, ROLLBACK is issued — guaranteeing that an exception or
// early return cannot leave an open transaction behind.
//
// Nested transactions are not supported: SQLite's BEGIN within an active
// transaction is a no-op/error, and this class does not use savepoints.
class Transaction {
public:
    explicit Transaction(Database& db);
    ~Transaction();

    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;

    // Commit the transaction. Returns false if COMMIT failed (the transaction
    // is then considered finished and will not be rolled back again).
    bool commit();

    // Explicitly roll back the transaction. Safe to call multiple times.
    void rollback() noexcept;

private:
    Database& db_;
    bool finished_;
};

// Runs `fn` inside a single transaction on `db`.
//
// Semantics:
//   - BEGIN is issued before fn runs.
//   - If fn throws, ROLLBACK is issued (via the Transaction destructor) and the
//     exception is re-thrown unchanged.
//   - If fn returns an error MemoryResult, ROLLBACK is issued and the original
//     error is returned unchanged.
//   - If fn returns success, COMMIT is issued; if COMMIT fails, a
//     RepositoryFailure error is returned.
//
// `fn` must be invocable with no arguments and return MemoryResult<void>.
template <typename Fn>
MemoryResult<void> runInTransaction(Database& db, Fn&& fn) {
    Transaction tx(db);
    MemoryResult<void> result;
    try {
        result = fn();
    } catch (...) {
        // The Transaction destructor will roll back; rethrow the original
        // exception so it is not swallowed.
        throw;
    }
    if (!result.ok()) {
        tx.rollback();
        return result;
    }
    if (!tx.commit()) {
        return MemoryError{MemoryErrorCode::RepositoryFailure,
                           "Transaction: commit failed: " + db.lastError()};
    }
    return MemoryResult<void>{};
}

} // namespace memory::sqlite
