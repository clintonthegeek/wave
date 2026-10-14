// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>

#include <QSqlQuery>

/// The DDL of docs/specs/0002-wave-0.1-sqlite-schema.md, transcribed.
///
/// This header exists so that "the schema is binding and verified against real
/// SQLite" stays true: the statements below are the spec's statements, in the
/// spec's order, with the spec's column names, and nothing here is a
/// convenience rewrite of them. A schema change is a spec amendment
/// (schema §4), not an edit to a string.
///
/// Two things deliberately do **not** appear, because the spec says so:
///
///   * No `sequence` table. `(conversation_id, seq)` is the primary key of
///     `event`, so seq uniqueness *is* the constraint, and a sequence table
///     would be a second source of truth for a number the log already
///     determines (schema §1.2).
///   * No index on `occurred_at`. Ordering is by `seq`, never by time
///     (protocol §2); an index here would invite the wrong query.
///
/// The `local.db` tables (§2) are transcribed too, so that the databases this
/// code opens *are* the schema document rather than a subset of it. Inline
/// formatting is event-derived typed state and has no offset-based table.
namespace Wave
{
namespace Schema
{

/// The `wave.db` `user_version` this build writes and the newest it can open.
constexpr int kWaveDbVersion = 2;

/// Every CREATE statement for `wave.db`, in dependency order. Idempotent in the
/// sense that it may be run against an existing database: each statement is
/// `CREATE ... IF NOT EXISTS` so opening a store never destroys data.
QByteArray waveDbDdl();

/// The single view `wave.db` needs, verbatim from schema §3.2.
QByteArray threadOrderViewDdl();

/// Every CREATE statement for `local.db` (§2). Transcribed for the same reason
/// and for the same fidelity; T-006 opens `wave.db` only, and `local.db` is
/// read state and the snapshot cache — the non-canonical half.
///
/// **This DDL is not a migration.** `CREATE TABLE IF NOT EXISTS` does not add a
/// column to a table that already exists, which was verified against real SQLite
/// rather than reasoned about: a `local.db` written by T-008 and then opened with
/// only this string applied still had a three-column `read_state`, and every query
/// naming `read_state.archived` failed with "no such column". `LocalStore::open`
/// owns the `user_version` gate and the `ALTER TABLE`; this string only describes
/// the shape a *fresh* file is created with.
QByteArray localDbDdl();

/// The `local.db` `user_version` this build writes and the newest it can open.
///
/// Version 1 was the original three-column `read_state`; version 2 added
/// `archived` (T-116), version 3 adds per-stream producer authority (T-408),
/// version 4 adds actor-local document undo snapshots (T-404), version 5
/// replaces the alpha conversation snapshot cache (T-501), version 6
/// replaces the alpha per-operation outgoing queue (T-502), and version 7
/// adds rejected-batch recovery dispositions and replacement links (T-1001).
/// A file stamped higher is refused rather than downgraded,
/// which is schema §7's rule for `wave.db` applied to `local.db` too: misreading a
/// newer read state is worse than refusing to open it, because the cursors in it
/// are the only record of what an actor has read.
constexpr int kLocalDbVersion = 7;

/// Executes a multi-statement DDL script.
///
/// `QSqlQuery::exec` refuses more than one statement at a time ("Unable to execute
/// multiple statements at a time"), and every DDL this module produces is a script.
/// So the script is split here, by a splitter that tracks single-quoted strings and
/// `--` line comments — the schema contains both, and `CHECK (instr(id, '@') > 1)`
/// has an apostrophe that must not open a string.
///
/// Returns false and leaves the failing statement's error on `query`.
bool applyDdl(QSqlQuery &query, const QByteArray &ddl);

} // namespace Schema
} // namespace Wave
