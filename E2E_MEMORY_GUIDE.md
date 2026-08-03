# E2E Memory Database — Operator Guide

## 1. Overview

This document describes the safe, operator-level workflow for testing the
Memory subsystem **without touching the production database**.

All operations use the `memory_e2e` CLI tool, which:
- Opens a **dedicated** database file (never the default one).
- Applies migrations automatically on first open.
- Adds records via `MemoryFacade` (the normal write path).
- Performs **read-only** retrieval via `IMemoryRetriever`.
- Never prints memory contents to logs.

---

## 2. Prerequisites

- Build the project: `cd build && make -j$(nproc)`
- The `memory_e2e` binary must be available in `build/`.

---

## 3. Create a Dedicated Test Database

```bash
# Step 1: Create a separate directory for E2E testing
mkdir -p /tmp/raya-e2e

# Step 2: Initialize the database (applies migrations automatically)
./memory_e2e init /tmp/raya-e2e/test.db

# Expected output:
# Database initialized: /tmp/raya-e2e/test.db
```

---

## 4. Add a Memory Record

```bash
# Add a preference record (natural Russian text)
./memory_e2e add /tmp/raya-e2e/test.db \
  "Пользователь предпочитает кофе латте без сахара" \
  preference ordinary

# Expected output:
# Record added: Пользователь предпочитает кофе латте без сахара
```

**Parameters:**
- `<db_path>` — path to the E2E database file
- `<text>` — the memory text (any language, any special characters)
- `[kind]` — `fact` (default), `preference`, `event`, `relationship`,
  `experience`, `summary`, `hypothesis`, `decision`
- `[sensitivity]` — `ordinary` (default), `personal`, `confidential`

---

## 5. Perform Read-Only Retrieval

```bash
# Lexical search (FTS5-based, no embeddings)
./memory_e2e retrieve /tmp/raya-e2e/test.db "кофе" 5

# Expected output:
# Retrieved 1 record(s):
#   - [preference] Пользователь предпочитает кофе латте без сахара (conf=0.85, imp=0.5, sens=ordinary)
```

**Parameters:**
- `<query>` — the search query (terms are split and sanitized for FTS5)
- `[max_results]` — maximum number of results (default: 5)

**Safety guarantees:**
- The retriever is **read-only** — no writes to the database.
- `Confidential` records are **excluded** at the SQL level.
- No logging of memory contents.

---

## 6. Count Records (Read-Only)

```bash
./memory_e2e count /tmp/raya-e2e/test.db

# Expected output:
# Total retrievable records: 1
```

---

## 7. Smoke Test Scenario

This is a **manual, reproducible** scenario for verifying the complete
Memory retrieval pipeline. **Do NOT run this in CTest.**

### Step-by-Step

1. **Create a separate E2E directory:**
   ```bash
   mkdir -p /tmp/raya-e2e-smoke
   ```

2. **Configure a separate Memory DB path:**
   Use `/tmp/raya-e2e-smoke/test.db` (not the default `memory.db`).

3. **Enable retrieval:**
   In the configuration file, set:
   ```toml
   [memory.retrieval]
   enabled = true
   max_results = 5
   max_context_chars = 4000
   ```

4. **Add a test record:**
   ```bash
   ./memory_e2e add /tmp/raya-e2e-smoke/test.db \
     "Пользователь предпочитает кофе латте без сахара" \
     preference ordinary
   ```

5. **Verify retrieval with operator tool:**
   ```bash
   ./memory_e2e retrieve /tmp/raya-e2e-smoke/test.db "кофе" 5
   ```
   **Expected:** 1 record returned.

6. **Start the application:**
   ```bash
   # Run ai_agent with the E2E configuration
   ./ai_agent --config /tmp/raya-e2e-smoke/config.toml
   ```

7. **Ask the question:**
   Send a message via Telegram:
   ```
   Какой кофе я предпочитаю?
   ```

8. **Confirm retrieval result (safe technical verification):**
   Check the application logs for:
   - `"Memory retrieval enabled"`
   - `"Memory context: X item(s) retrieved"`
   - **NOT** the actual memory text (only the count).

9. **Restart and verify persistence:**
   - Stop the application (Ctrl+C or `close` command).
   - Restart the application.
   - Ask the same question again.
   - **Expected:** Same retrieval result (persistence verified).

10. **Disable retrieval and verify no Memory Context:**
    - Update configuration: `enabled = false`
    - Restart the application.
    - Ask the same question.
    - **Expected:** No Memory Context message in logs.

11. **Clean up:**
    ```bash
    rm -rf /tmp/raya-e2e-smoke
    ```

---

## 8. Network Smoke Test

**NOT included in CTest.** Do NOT run automatically.

If network-based verification is needed:
1. Run the application with a real LLM endpoint.
2. Send the question via Telegram.
3. Verify the response includes the memory context.
4. This requires external dependencies (Telegram bot, LLM API) and
   must be performed manually.

---

## 9. Safety Notes

- **Never** use the production database path for E2E testing.
- **Never** enable `confidential` sensitivity for test records.
- **Never** print memory contents to logs (the tool does not do this).
- **Always** clean up E2E directories after testing.

---

## 10. Troubleshooting

| Symptom | Cause | Fix |
|---------|-------|-----|
| `ERROR: failed to open database` | Directory doesn't exist | Create parent directory: `mkdir -p /tmp/raya-e2e` |
| `Retrieved 0 record(s)` | Query doesn't match FTS terms | Use terms from the record (e.g., "кофе" instead of "предпочитаю") |
| `ERROR: prepare failed` | Database schema mismatch | Re-run `memory_e2e init` to apply migrations |
