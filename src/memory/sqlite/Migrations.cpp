#include "core/memory/sqlite/Migrations.h"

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
                created_at      INTEGER NOT NULL,
                updated_at      INTEGER NOT NULL,
                temporal_start  INTEGER,
                temporal_end    INTEGER,
                temporal_precision TEXT,
                attributes_json TEXT    NOT NULL,
                schema_version  INTEGER NOT NULL,
                CHECK (kind IN ('Fact','Event','Preference','Relationship',
                               'Experience','Summary','Hypothesis','Decision')),
                CHECK (origin IN ('UserStatement','DirectObservation',
                                 'ModelInference','Imported','SystemGenerated')),
                CHECK (status IN ('Active','Superseded','Retracted','Archived')),
                CHECK (sensitivity IN ('Ordinary','Personal','Confidential')),
                CHECK (temporal_precision IS NULL OR temporal_precision IN
                       ('Exact','Day','Month','Year','Approximate','Unknown')),
                CHECK (confidence >= 0.0 AND confidence <= 1.0),
                CHECK (importance >= 0.0 AND importance <= 1.0),
                CHECK (created_at <= updated_at),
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
        }
    };
    return migrations;
}

} // namespace memory::sqlite
