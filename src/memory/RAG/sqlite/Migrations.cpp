#include "core/memory/RAG/sqlite/Migrations.h"

namespace memory::sqlite {

const std::vector<Migration>& registeredMigrations() {
    static const std::vector<Migration> migrations = {
        {
            1,
            "001_initial_memory_schema",
            // -----------------------------------------------------------------
            // Migration 001: initial Memory schema
            // -----------------------------------------------------------------
            R"SQL(
            -- ---------------------------------------------------------------
            -- Memory records
            -- ---------------------------------------------------------------
            CREATE TABLE IF NOT EXISTS memory_records (
                id              TEXT    PRIMARY KEY NOT NULL,
                kind            TEXT    NOT NULL,
                origin          TEXT    NOT NULL,
                status          TEXT    NOT NULL,
                text            TEXT    NOT NULL,
                confidence      REAL    NOT NULL,
                importance      REAL    NOT NULL,
                sensitivity     TEXT    NOT NULL,
                visibility      TEXT    NOT NULL,
                owner_id        TEXT    NOT NULL,
                created_at      INTEGER NOT NULL,
                updated_at      INTEGER NOT NULL,
                observed_at     INTEGER NOT NULL,
                temporal_start  INTEGER,
                temporal_end    INTEGER,
                temporal_precision TEXT,
                attributes_json TEXT    NOT NULL,
                schema_version  INTEGER NOT NULL,
                CHECK (kind IN ('Unknown','Fact','Event','Preference','Relationship',
                                'Experience','Summary','Hypothesis','Decision')),
                CHECK (origin IN ('UserStatement','DirectObservation',
                                  'ModelInference','Imported','SystemGenerated')),
                CHECK (status IN ('Active','Superseded','Retracted','Archived')),
                CHECK (sensitivity IN ('Ordinary','Personal','Confidential')),
                CHECK (visibility IN ('OwnerOnly','SharedKnowledge','RayaOnly')),
                CHECK (temporal_precision IS NULL OR temporal_precision IN
                       ('Exact','Day','Month','Year','Approximate','Unknown')),
                CHECK (confidence >= 0.0 AND confidence <= 1.0),
                CHECK (importance >= 0.0 AND importance <= 1.0),
                CHECK (created_at <= updated_at),
                CHECK (observed_at <= updated_at),
                CHECK (temporal_start IS NULL OR temporal_end IS NULL
                       OR temporal_end >= temporal_start),
                CHECK (schema_version > 0)
            );

            CREATE INDEX IF NOT EXISTS idx_memory_records_status
                ON memory_records(status);

            CREATE INDEX IF NOT EXISTS idx_memory_records_kind
                ON memory_records(kind);

            -- ---------------------------------------------------------------
            -- Links between memory records (directed)
            -- ---------------------------------------------------------------
            CREATE TABLE IF NOT EXISTS memory_links (
                from_id  TEXT NOT NULL,
                to_id    TEXT NOT NULL,
                type     TEXT NOT NULL,
                PRIMARY KEY (from_id, to_id, type),
                FOREIGN KEY (from_id) REFERENCES memory_records(id)
                    ON DELETE CASCADE,
                FOREIGN KEY (to_id) REFERENCES memory_records(id)
                    ON DELETE CASCADE,
                CHECK (from_id != to_id),
                CHECK (type IN ('BasedOn','Supports','Contradicts',
                               'Supersedes','Summarizes','RelatedTo'))
            );

            CREATE INDEX IF NOT EXISTS idx_memory_links_from
                ON memory_links(from_id);
            CREATE INDEX IF NOT EXISTS idx_memory_links_to
                ON memory_links(to_id);

            -- ---------------------------------------------------------------
            -- Entity links (memory <-> entity, no entity table)
            -- ---------------------------------------------------------------
            CREATE TABLE IF NOT EXISTS memory_entity_links (
                memory_id  TEXT NOT NULL,
                entity_id  TEXT NOT NULL,
                role       TEXT NOT NULL,
                PRIMARY KEY (memory_id, entity_id, role),
                FOREIGN KEY (memory_id) REFERENCES memory_records(id)
                    ON DELETE CASCADE,
                CHECK (role IN ('Subject','Object','Participant',
                               'Location','Related'))
            );

            CREATE INDEX IF NOT EXISTS idx_memory_entity_links_memory
                ON memory_entity_links(memory_id);
            CREATE INDEX IF NOT EXISTS idx_memory_entity_links_entity
                ON memory_entity_links(entity_id);

            -- ---------------------------------------------------------------
            -- Evidence (sources for memory records)
            -- ---------------------------------------------------------------
            CREATE TABLE IF NOT EXISTS memory_evidence (
                id          TEXT    PRIMARY KEY NOT NULL,
                memory_id   TEXT    NOT NULL,
                type        TEXT    NOT NULL,
                source_ref  TEXT    NOT NULL,
                excerpt     TEXT,
                created_at  INTEGER NOT NULL,
                FOREIGN KEY (memory_id) REFERENCES memory_records(id)
                    ON DELETE CASCADE,
                CHECK (type IN ('Message','Observation','ImportedDocument',
                               'ModelDerivation','SystemEvent'))
            );

            CREATE INDEX IF NOT EXISTS idx_memory_evidence_memory
                ON memory_evidence(memory_id);

            -- ---------------------------------------------------------------
            -- Schema migrations tracking table
            -- ---------------------------------------------------------------
            CREATE TABLE IF NOT EXISTS schema_migrations (
                version     INTEGER PRIMARY KEY NOT NULL,
                name        TEXT    NOT NULL,
                applied_at  INTEGER NOT NULL
            );
            )SQL"
        },
        {
            2,
            "002_memory_records_text_not_empty",
            // ---------------------------------------------------------------
            // Enforces the domain invariant "text must not be empty after
            // trimming" at the database level. SQLite cannot ALTER TABLE
            // ADD CHECK on an existing table, so a BEFORE INSERT trigger is
            // used instead. The trigger also fires for UPSERT
            // (INSERT ... ON CONFLICT DO UPDATE), because the BEFORE INSERT
            // trigger runs before the conflict resolution path.
            // ---------------------------------------------------------------
            R"SQL(
            CREATE TRIGGER IF NOT EXISTS trg_memory_records_text_not_empty
            BEFORE INSERT ON memory_records
            WHEN length(trim(NEW.text)) = 0
            BEGIN
                SELECT RAISE(ABORT,
                    'memory_records.text must not be empty after trimming');
            END;
            )SQL"
        },
        {
            3,
            "003_memory_records_fts5_index",
            // ---------------------------------------------------------------
            // Creates an FTS5 full-text search index over memory_records.text.
            //
            // Uses external content table (content='memory_records') so the
            // FTS index does not duplicate data. The FTS table references
            // memory_records via its internal rowid.
            //
            // Three triggers keep the index synchronized on INSERT, UPDATE,
            // and DELETE. The 'delete' command uses old.rowid to identify
            // the row to remove from the index.
            //
            // Existing rows are backfilled in the same migration.
            //
            // Tokenizer: unicode61 — supports Unicode text including Russian.
            //
            // Status filtering is done at query time by joining with
            // memory_records, because the FTS index stores all records
            // regardless of status.
            // ---------------------------------------------------------------
            R"SQL(
            CREATE VIRTUAL TABLE IF NOT EXISTS memory_records_fts USING fts5(
                text,
                content='memory_records',
                content_rowid='rowid',
                tokenize = 'unicode61'
            );

            -- Backfill existing records.
            INSERT INTO memory_records_fts(rowid, text)
            SELECT rowid, text FROM memory_records;

            -- Sync on INSERT.
            CREATE TRIGGER IF NOT EXISTS trg_memory_records_fts_ai
            AFTER INSERT ON memory_records BEGIN
                INSERT INTO memory_records_fts(rowid, text)
                VALUES (new.rowid, new.text);
            END;

            -- Sync on DELETE.
            CREATE TRIGGER IF NOT EXISTS trg_memory_records_fts_ad
            AFTER DELETE ON memory_records BEGIN
                INSERT INTO memory_records_fts(memory_records_fts, rowid, text)
                VALUES ('delete', old.rowid, old.text);
            END;

            -- Sync on UPDATE (delete old index entry, insert new).
            CREATE TRIGGER IF NOT EXISTS trg_memory_records_fts_au
            AFTER UPDATE ON memory_records BEGIN
                INSERT INTO memory_records_fts(memory_records_fts, rowid, text)
                VALUES ('delete', old.rowid, old.text);
                INSERT INTO memory_records_fts(rowid, text)
                VALUES (new.rowid, new.text);
            END;
            )SQL"
        },
        {
            4,
            "004_add_owner_visibility_observed_at",
            // ---------------------------------------------------------------
            // Migration 004: adds owner_id, visibility, and observed_at
            // columns to memory_records.
            //
            // SQLite requires table recreation to add CHECK constraints.
            // Steps:
            //   1. Drop FTS sync triggers (they reference the old table).
            //   2. Rename old table to _old.
            //   3. Create new table with new schema.
            //   4. Copy all existing rows, filling defaults for new columns.
            //   5. Drop _old table.
            //   6. Recreate memory_evidence with corrected FK (FK references
            //      _memory_records_old because the original table was renamed).
            //
            // Defaults:
            //   owner_id   = '' (empty string — must be updated by caller)
            //   visibility  = 'OwnerOnly'
            //   observed_at = 0 (Unix epoch — must be updated by caller)
            // ---------------------------------------------------------------
            R"SQL(
            -- Drop FTS sync triggers BEFORE renaming the table.
            -- These triggers reference memory_records and become invalid
            -- after RENAME, so we must remove them first.
            DROP TRIGGER IF EXISTS trg_memory_records_fts_ai;
            DROP TRIGGER IF EXISTS trg_memory_records_fts_ad;
            DROP TRIGGER IF EXISTS trg_memory_records_fts_au;

            ALTER TABLE memory_records RENAME TO _memory_records_old;

            CREATE TABLE memory_records (
                id              TEXT    PRIMARY KEY NOT NULL,
                kind            TEXT    NOT NULL,
                origin          TEXT    NOT NULL,
                status          TEXT    NOT NULL,
                text            TEXT    NOT NULL,
                confidence      REAL    NOT NULL,
                importance      REAL    NOT NULL,
                sensitivity     TEXT    NOT NULL,
                visibility      TEXT    NOT NULL DEFAULT 'OwnerOnly',
                owner_id        TEXT    NOT NULL DEFAULT '',
                created_at      INTEGER NOT NULL,
                updated_at      INTEGER NOT NULL,
                observed_at     INTEGER NOT NULL DEFAULT 0,
                temporal_start  INTEGER,
                temporal_end    INTEGER,
                temporal_precision TEXT,
                attributes_json TEXT    NOT NULL,
                schema_version  INTEGER NOT NULL,
                CHECK (kind IN ('Unknown','Fact','Event','Preference','Relationship',
                                'Experience','Summary','Hypothesis','Decision')),
                CHECK (origin IN ('UserStatement','DirectObservation',
                                  'ModelInference','Imported','SystemGenerated')),
                CHECK (status IN ('Active','Superseded','Retracted','Archived')),
                CHECK (sensitivity IN ('Ordinary','Personal','Confidential')),
                CHECK (visibility IN ('OwnerOnly','SharedKnowledge','RayaOnly')),
                CHECK (temporal_precision IS NULL OR temporal_precision IN
                       ('Exact','Day','Month','Year','Approximate','Unknown')),
                CHECK (confidence >= 0.0 AND confidence <= 1.0),
                CHECK (importance >= 0.0 AND importance <= 1.0),
                CHECK (created_at <= updated_at),
                CHECK (observed_at <= updated_at),
                CHECK (temporal_start IS NULL OR temporal_end IS NULL
                       OR temporal_end >= temporal_start),
                CHECK (schema_version > 0)
            );

            INSERT INTO memory_records (
                id, kind, origin, status, text, confidence, importance,
                sensitivity, created_at, updated_at, temporal_start,
                temporal_end, temporal_precision, attributes_json, schema_version
            )
            SELECT id, kind, origin, status, text, confidence, importance,
                   sensitivity, created_at, updated_at, temporal_start,
                   temporal_end, temporal_precision, attributes_json, schema_version
            FROM _memory_records_old;

            -- ---------------------------------------------------------------
            -- Recreate memory_evidence with corrected FK reference.
            -- The original FK referenced "memory_records" which is now
            -- "_memory_records_old". We recreate the table with the correct FK.
            -- ---------------------------------------------------------------
            DROP TABLE IF EXISTS memory_evidence;

            CREATE TABLE memory_evidence (
                id          TEXT    PRIMARY KEY NOT NULL,
                memory_id   TEXT    NOT NULL,
                type        TEXT    NOT NULL,
                source_ref  TEXT    NOT NULL,
                excerpt     TEXT,
                created_at  INTEGER NOT NULL,
                FOREIGN KEY (memory_id) REFERENCES memory_records(id)
                    ON DELETE CASCADE,
                CHECK (type IN ('Message','Observation','ImportedDocument',
                               'ModelDerivation','SystemEvent'))
            );

            CREATE INDEX IF NOT EXISTS idx_memory_evidence_memory
                ON memory_evidence(memory_id);

            -- ---------------------------------------------------------------
            -- Recreate the text_not_empty trigger (lost with old table).
            -- ---------------------------------------------------------------
            CREATE TRIGGER IF NOT EXISTS trg_memory_records_text_not_empty
            BEFORE INSERT ON memory_records
            WHEN length(trim(NEW.text)) = 0
            BEGIN
                SELECT RAISE(ABORT,
                    'memory_records.text must not be empty after trimming');
            END;

            -- ---------------------------------------------------------------
            -- Recreate the FTS5 index and sync triggers (lost with old table
            -- and invalidated by rowid changes).
            -- ---------------------------------------------------------------
            DROP TABLE IF EXISTS memory_records_fts;

            CREATE VIRTUAL TABLE memory_records_fts USING fts5(
                text,
                content='memory_records',
                content_rowid='rowid',
                tokenize = 'unicode61'
            );

            -- Backfill existing records.
            INSERT INTO memory_records_fts(rowid, text)
            SELECT rowid, text FROM memory_records;

            -- Sync on INSERT.
            CREATE TRIGGER IF NOT EXISTS trg_memory_records_fts_ai
            AFTER INSERT ON memory_records BEGIN
                INSERT INTO memory_records_fts(rowid, text)
                VALUES (new.rowid, new.text);
            END;

            -- Sync on DELETE.
            CREATE TRIGGER IF NOT EXISTS trg_memory_records_fts_ad
            AFTER DELETE ON memory_records BEGIN
                INSERT INTO memory_records_fts(memory_records_fts, rowid, text)
                VALUES ('delete', old.rowid, old.text);
            END;

            -- Sync on UPDATE (delete old index entry, insert new).
            CREATE TRIGGER IF NOT EXISTS trg_memory_records_fts_au
            AFTER UPDATE ON memory_records BEGIN
                INSERT INTO memory_records_fts(memory_records_fts, rowid, text)
                VALUES ('delete', old.rowid, old.text);
                INSERT INTO memory_records_fts(rowid, text)
                VALUES (new.rowid, new.text);
            END;

            DROP TABLE _memory_records_old;
            )SQL"
        },
        {
            5,
            "005_create_memory_embeddings_table",
            // ---------------------------------------------------------------
            // Migration 005: creates memory_embeddings table for vector search.
            // Stores embedding vectors as BLOB (3072 * sizeof(float) = 12288 bytes).
            // Foreign key with CASCADE ensures embeddings are deleted when
            // the corresponding memory record is deleted.
            // ---------------------------------------------------------------
            R"SQL(
            CREATE TABLE memory_embeddings (
                memory_id  TEXT    PRIMARY KEY NOT NULL,
                embedding  BLOB    NOT NULL,
                FOREIGN KEY (memory_id) REFERENCES memory_records(id)
                    ON DELETE CASCADE
            );
            )SQL"
        }
    };
    return migrations;
}

} // namespace memory::sqlite
