// SPDX-License-Identifier: GPL-3.0-or-later
#include "wave/Schema.h"

namespace Wave
{
namespace Schema
{

QByteArray waveDbDdl()
{
    return QByteArrayLiteral(R"SQL(
PRAGMA foreign_keys = ON;

-- §1.1 identity only, immutable. No title, no seq, no flags: everything
-- mutable lives in a derived table, which is what makes "the log is canonical"
-- structurally true rather than aspirational (§0 rule 2).
CREATE TABLE IF NOT EXISTS conversation (
    id          TEXT    NOT NULL PRIMARY KEY,   -- '<32 lowercase hex>@<host>'
    host        TEXT    NOT NULL,              -- authoritative host; fixed at creation
    creator     TEXT    NOT NULL,              -- actor address
    created_at  INTEGER NOT NULL,              -- ms since epoch, host clock
    CHECK (instr(id, '@') > 1)
) STRICT;

-- §1.2 the canonical log. (conversation_id, seq) being the primary key *is*
-- the seq-uniqueness constraint.
CREATE TABLE IF NOT EXISTS event (
    conversation_id  TEXT    NOT NULL,
    seq              INTEGER NOT NULL,
    event_id         TEXT    NOT NULL,          -- sha256 canonical(event)[:128], hex
    type             TEXT    NOT NULL,
    actor            TEXT    NOT NULL,
    occurred_at      INTEGER NOT NULL,          -- client clock, informational
    recorded_at      INTEGER NOT NULL,          -- host clock, authoritative
    payload          TEXT    NOT NULL,          -- canonical JSON, one schema per type
    prev_hash        BLOB,                      -- 21 bytes; NULL only at seq 1
    history_hash     BLOB    NOT NULL,          -- 21 bytes
    origin_host      TEXT    NOT NULL,

    PRIMARY KEY (conversation_id, seq),
    FOREIGN KEY (conversation_id) REFERENCES conversation(id)
        ON DELETE CASCADE DEFERRABLE INITIALLY DEFERRED
) STRICT;

CREATE UNIQUE INDEX IF NOT EXISTS event_by_id   ON event(event_id);
CREATE INDEX        IF NOT EXISTS event_by_type ON event(conversation_id, type, seq);

-- ADR 0011: rebuildable binding of CRDT producer actors to authenticated
-- principals and one document stream. The canonical event remains the source;
-- this registry only prevents actor reuse across users or scopes.
CREATE TABLE IF NOT EXISTS document_producer (
    actor_id         BLOB    NOT NULL PRIMARY KEY CHECK(length(actor_id) = 16),
    source           TEXT    NOT NULL CHECK(source IN ('device', 'server')),
    principal        TEXT    NOT NULL,
    conversation_id  TEXT    NOT NULL,
    block_id         TEXT    NOT NULL,
    document_epoch   INTEGER NOT NULL CHECK(document_epoch > 0),
    last_counter     BLOB    NOT NULL CHECK(length(last_counter) = 8),
    FOREIGN KEY (conversation_id) REFERENCES conversation(id) ON DELETE CASCADE
) STRICT;

-- §1.3 idempotency. Retained after the fact so a retried batch gets the
-- *original* answer rather than a fresh evaluation.
CREATE TABLE IF NOT EXISTS applied_batch (
    -- Final outcomes are retained per actor/submission, including refusals and
    -- rejections. Identical contents may represent distinct submissions.
    actor          TEXT    NOT NULL,
    batch_id       TEXT    NOT NULL,  -- persisted submission id
    received_at    INTEGER NOT NULL,
    first_seq      INTEGER NOT NULL,
    last_seq       INTEGER NOT NULL,
    outcome        TEXT    NOT NULL CHECK (outcome IN ('applied', 'rejected', 'refused')),
    conversation_id TEXT,             -- NULL only for legacy receipts
    content_hash    TEXT,             -- NULL only for legacy receipts
    results         BLOB,             -- versioned final per-operation outcomes
    PRIMARY KEY (actor, batch_id)
) STRICT;

-- §1.4 projections. Every table below here is rebuildable by DROP + replay,
-- and there MUST be a test that does exactly that (§0 rule 1).

CREATE TABLE IF NOT EXISTS conversation_state (
    conversation_id  TEXT    NOT NULL PRIMARY KEY,
    title            TEXT    NOT NULL DEFAULT '',
    seq_high_water   INTEGER NOT NULL DEFAULT 0,  -- highest applied seq
    committed_seq    INTEGER NOT NULL DEFAULT 0,  -- highest durably persisted
    FOREIGN KEY (conversation_id) REFERENCES conversation(id) ON DELETE CASCADE
) STRICT;

CREATE TABLE IF NOT EXISTS thread (
    thread_id         TEXT    NOT NULL,  -- 'root' or 't:<16 hex>'
    conversation_id   TEXT    NOT NULL,
    anchor_block_id   TEXT,                          -- NULL for the root thread
    anchor_position   TEXT,                          -- exact wpos2 token or NULL
    created_seq       INTEGER NOT NULL,
    PRIMARY KEY (conversation_id, thread_id),
    FOREIGN KEY (conversation_id) REFERENCES conversation(id) ON DELETE CASCADE
) STRICT;

CREATE INDEX IF NOT EXISTS thread_by_conversation ON thread(conversation_id, anchor_block_id);

-- ADR 0009/0010: a retained reply marker pin is rebuilt from its creating event.
-- Initial adoption does not collect or release pins.
CREATE TABLE IF NOT EXISTS anchor_pin (
    conversation_id TEXT NOT NULL,
    thread_id       TEXT NOT NULL,
    block_id        TEXT NOT NULL,
    document_epoch  INTEGER NOT NULL,
    position        TEXT NOT NULL,
    created_seq     INTEGER NOT NULL,
    event_id        TEXT NOT NULL UNIQUE,
    PRIMARY KEY (conversation_id, thread_id),
    FOREIGN KEY (conversation_id) REFERENCES conversation(id) ON DELETE CASCADE
) STRICT;

CREATE TABLE IF NOT EXISTS block (
    block_id          TEXT    NOT NULL PRIMARY KEY,
    conversation_id   TEXT    NOT NULL,
    thread_id         TEXT    NOT NULL,
    sort_key          TEXT    NOT NULL,          -- manifest projection-owned; ADR 0006
    body              TEXT    NOT NULL DEFAULT '',
    body_format       TEXT    NOT NULL DEFAULT 'text/plain',
    attrs             TEXT    NOT NULL DEFAULT '{}',
    author            TEXT    NOT NULL,
    revision          INTEGER NOT NULL DEFAULT 1,
    deleted           INTEGER NOT NULL DEFAULT 0 CHECK (deleted IN (0, 1)),
    created_seq       INTEGER NOT NULL,
    last_changed_seq  INTEGER NOT NULL,
    FOREIGN KEY (conversation_id) REFERENCES conversation(id) ON DELETE CASCADE,
    -- §4 lists this as worth doing now rather than deferring: `attrs` is JSON, so
    -- SQLite cannot constrain its *shape*, but it can at least refuse a value that
    -- is not JSON. The stored bytes are always Canonical::attrsJson's, so this
    -- holds for every row this code writes and catches corruption if it does not.
    CHECK (json_valid(attrs))
) STRICT;

CREATE INDEX IF NOT EXISTS block_by_thread ON block(conversation_id, thread_id, sort_key, block_id);
CREATE INDEX IF NOT EXISTS block_by_conv   ON block(conversation_id, last_changed_seq);

CREATE TABLE IF NOT EXISTS block_contributor (
    block_id   TEXT    NOT NULL,
    actor      TEXT    NOT NULL,
    first_seq  INTEGER NOT NULL,
    last_seq   INTEGER NOT NULL,
    PRIMARY KEY (block_id, actor)
) STRICT;

CREATE TABLE IF NOT EXISTS participant (
    conversation_id  TEXT    NOT NULL,
    actor            TEXT    NOT NULL,
    role             TEXT    NOT NULL CHECK (role IN ('owner', 'participant', 'reader')),
    joined_seq       INTEGER NOT NULL,
    left_seq         INTEGER,                    -- NULL while a member
    PRIMARY KEY (conversation_id, actor),
    FOREIGN KEY (conversation_id) REFERENCES conversation(id) ON DELETE CASCADE
) STRICT;

)SQL");
}

QByteArray threadOrderViewDdl()
{
    // §3.2. Deliberately exposes no depth column: nesting depth is derived from
    // the thread tree at read time, because a cached depth is a lie waiting for
    // a block.move.
    return QByteArrayLiteral(R"SQL(
CREATE VIEW IF NOT EXISTS thread_order AS
SELECT b.conversation_id, b.thread_id, b.block_id, b.sort_key,
       b.author, b.revision, b.deleted, b.created_seq, b.last_changed_seq
FROM block b
ORDER BY b.conversation_id, b.thread_id, b.sort_key, b.block_id COLLATE BINARY;
)SQL");
}

QByteArray localDbDdl()
{
    return QByteArrayLiteral(R"SQL(
PRAGMA journal_mode = WAL;

CREATE TABLE IF NOT EXISTS read_state (
    actor            TEXT    NOT NULL,
    conversation_id  TEXT    NOT NULL,
    last_seen_seq    INTEGER NOT NULL,
    archived         INTEGER NOT NULL DEFAULT 0,   -- T-116, ADR 0008: Inbox membership
    PRIMARY KEY (actor, conversation_id)
) STRICT;

CREATE TABLE IF NOT EXISTS outgoing_batch (
    actor            TEXT    NOT NULL,
    batch_id         TEXT    NOT NULL,
    conversation_id  TEXT    NOT NULL,
    created_at       INTEGER NOT NULL,
    operations       BLOB    NOT NULL CHECK (length(operations) <= 16777216),
    state            TEXT    NOT NULL CHECK (state IN ('pending', 'in_flight', 'applied', 'rejected', 'refused')),
    receipt          BLOB,
    PRIMARY KEY (actor, batch_id)
) STRICT;

CREATE TABLE IF NOT EXISTS outgoing_recovery_resolution (
    actor                 TEXT NOT NULL,
    source_batch_id       TEXT NOT NULL,
    disposition           TEXT NOT NULL CHECK (disposition IN ('replaced', 'discarded')),
    replacement_batch_id  TEXT,
    resolved_at           INTEGER NOT NULL,
    PRIMARY KEY (actor, source_batch_id),
    FOREIGN KEY (actor, source_batch_id)
        REFERENCES outgoing_batch(actor, batch_id),
    FOREIGN KEY (actor, replacement_batch_id)
        REFERENCES outgoing_batch(actor, batch_id),
    CHECK ((disposition = 'replaced' AND replacement_batch_id IS NOT NULL)
        OR (disposition = 'discarded' AND replacement_batch_id IS NULL))
) STRICT;

CREATE INDEX IF NOT EXISTS outgoing_batch_retry ON outgoing_batch(actor, state, created_at, batch_id);

CREATE TABLE IF NOT EXISTS local_snapshot (
    actor            TEXT    NOT NULL,
    conversation_id  TEXT    NOT NULL,
    seq              INTEGER NOT NULL,
    history_hash     BLOB    NOT NULL CHECK (length(history_hash) = 21),
    serialised       BLOB    NOT NULL CHECK (length(serialised) <= 16777216),
    PRIMARY KEY (actor, conversation_id)
) STRICT;

CREATE TABLE IF NOT EXISTS document_producer (
    conversation_id  TEXT    NOT NULL,
    block_id         TEXT    NOT NULL,
    primitive        TEXT    NOT NULL CHECK (primitive IN ('text', 'format')),
    document_epoch   INTEGER NOT NULL CHECK (document_epoch > 0),
    actor_id         BLOB    NOT NULL UNIQUE CHECK (length(actor_id) = 16),
    next_counter     BLOB    NOT NULL CHECK (length(next_counter) = 8),
    PRIMARY KEY (conversation_id, block_id, primitive, document_epoch)
) STRICT;

-- Actor-local undo cursor/snapshot. This is never canonical conversation state;
-- the adapter validates it against the accepted prefix before restoration.
CREATE TABLE IF NOT EXISTS document_local_history (
    conversation_id  TEXT    NOT NULL,
    block_id         TEXT    NOT NULL,
    primitive        TEXT    NOT NULL CHECK (primitive IN ('text', 'format')),
    document_epoch   INTEGER NOT NULL CHECK (document_epoch > 0),
    snapshot         BLOB    NOT NULL,
    PRIMARY KEY (conversation_id, block_id, primitive, document_epoch)
) STRICT;

CREATE TABLE IF NOT EXISTS provisional (
    local_id         TEXT    NOT NULL PRIMARY KEY,
    conversation_id  TEXT    NOT NULL,
    type             TEXT    NOT NULL,
    payload          TEXT    NOT NULL,
    created_at       INTEGER NOT NULL
) STRICT;
)SQL");
}

bool applyDdl(QSqlQuery &query, const QByteArray &ddl)
{
    QByteArray statement;
    bool inString = false;
    bool inLineComment = false;

    const auto runOne = [&query, &statement](const QByteArray &text) {
        return text.trimmed().isEmpty() || query.exec(QString::fromUtf8(text));
    };

    for (qsizetype i = 0; i < ddl.size(); ++i) {
        const char c = ddl.at(i);

        if (inLineComment) {
            if (c == '\n') {
                inLineComment = false;
            }
            statement.append(c);
            continue;
        }
        if (inString) {
            // A doubled '' is an escaped apostrophe, not a terminator.
            if (c == '\'' && i + 1 < ddl.size() && ddl.at(i + 1) == '\'') {
                statement.append(c);
                statement.append(ddl.at(++i));
                continue;
            }
            if (c == '\'') {
                inString = false;
            }
            statement.append(c);
            continue;
        }
        if (c == '-' && i + 1 < ddl.size() && ddl.at(i + 1) == '-') {
            inLineComment = true;
            statement.append(c);
            continue;
        }
        if (c == '\'') {
            inString = true;
            statement.append(c);
            continue;
        }
        if (c == ';') {
            if (!runOne(statement)) {
                return false;
            }
            statement.clear();
            continue;
        }
        statement.append(c);
    }

    // A trailing statement with no semicolon is still a statement.
    return runOne(statement);
}

} // namespace Schema
} // namespace Wave
