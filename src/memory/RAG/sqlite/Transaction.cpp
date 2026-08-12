#include "core/memory/RAG/sqlite/Transaction.h"

#include <stdexcept>

namespace memory::sqlite {

Transaction::Transaction(Database& db) : db_(db), finished_(false) {
    if (!db_.beginTransaction()) {
        throw std::runtime_error(
            "Transaction: failed to BEGIN: " + db_.lastError());
    }
}

Transaction::~Transaction() {
    if (!finished_) {
        // Best-effort rollback; errors are ignored in a destructor.
        db_.rollbackTransaction();
    }
}

bool Transaction::commit() {
    if (finished_) {
        return false;
    }
    bool ok = db_.commitTransaction();
    // Mark as finished either way: a failed COMMIT typically leaves the
    // transaction automatically rolled back by SQLite.
    finished_ = true;
    return ok;
}

void Transaction::rollback() noexcept {
    if (!finished_) {
        db_.rollbackTransaction();
        finished_ = true;
    }
}

} // namespace memory::sqlite
