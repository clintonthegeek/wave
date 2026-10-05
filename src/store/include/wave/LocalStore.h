// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Refusal.h"
#include "wave/Types.h"

#include <QSqlDatabase>
#include <QString>

#include <optional>

namespace Wave
{

/// `local.db`: read state, and nothing that is canonical.
///
/// ## Why this is a separate file and a separate class
///
/// Protocol §6 and schema §2. `read_state` is **strictly local, per-device, never
/// federated, and never in the log**. Two reasons, both load-bearing:
///
///   * §3.1's authorisation is enforced by the host, so "what you have seen" is a
///     statement about the viewer's device, not about the shared object. Wave put
///     this in a per-user wavelet that was never federated at all, and paid for a
///     second object with its own host and provider to avoid federating one
///     integer. We get the same property by not putting it in the log.
///   * It is the only part of the read model that is *deliberately disposable*.
///     A conversation you have not opened is unread again after a reinstall, and
///     that is correct: the log remembers what happened, not what you saw.
///
/// ## Why `open()` takes a directory
///
/// `wave.db` and `local.db` sit in the same place, and schema §3.1's attach
/// convention depends on both being derivable from one root. Taking a directory
/// rather than two paths makes it impossible to construct a `local.db` that
/// belongs to a different installation than the `wave.db` beside it — which is
/// the shape of a bug where read state is written into one install and read from
/// another.
class LocalStore
{
public:
    /// `directory` must already exist; this class does not create it, because
    /// "where does this installation live" is `main.cpp`'s decision and
    /// `QStandardPaths` is not this layer's business.
    explicit LocalStore(QString directory);
    ~LocalStore();

    LocalStore(const LocalStore &) = delete;
    LocalStore &operator=(const LocalStore &) = delete;

    /// Opens/creates `local.db` and applies §2's DDL. Empty on success, and the
    /// reason is a diagnosis rather than "failed".
    std::optional<Failed> open();

    bool isOpen() const;
    QString path() const { return m_path; }

    /// §6: `last_seen_event_seq` for `(actor, conversation)`, or nothing when this
    /// device has never recorded one. Nothing and zero mean the same thing to the
    /// unread comparison, but they are different facts and this reports the
    /// difference: "never seen" is worth telling apart from "seen nothing", because
    /// only one of them is a row that exists.
    std::optional<Seq> lastSeen(const Actor &actor, const ConversationId &conversation) const;

    /// §6: advances `last_seen_event_seq` to `seq`.
    ///
    /// **Monotonic, and never decreases.** §6 is explicit that re-reading an old
    /// conversation MUST NOT un-advance it, and the reason is worth restating
    /// because it looks like a missing feature: `last_seen_seq` is a *cursor*, not
    /// a receipt. Walking back through a conversation is normal reading, and if it
    /// moved the cursor then walking backwards would mark everything you read as
    /// unread again.
    ///
    /// A `seq` below the current value is therefore accepted and ignored, not
    /// rejected — re-reading is legal, not an error. `Seq` above the conversation's
    /// high-water mark is also accepted, because §6 says so explicitly: it means
    /// the actor saw events a later ACL change removed from their view.
    ///
    /// Returns false and leaves the stored value untouched on a SQL failure.
    bool markSeen(const Actor &actor, const ConversationId &conversation, Seq seq);

    /// §6: `visible_seq > last_seen_event_seq`, where `visible` is the highest
    /// sequence this actor may see.
    ///
    /// The caller supplies `visible` rather than this class looking it up, and that
    /// is not an inconvenience to be tidied later. **What the actor may see is not
    /// a fact `local.db` holds** — it is a fact about the host's ACL, and at stage
    /// 2 it is *less* than a conversation's high-water mark for an actor who does
    /// not participate. Putting the lookup here would need a wave.db connection this
    /// class deliberately does not have, and would have produced a method that
    /// returned the wrong answer the moment ACL filtering exists.
    ///
    /// A missing `last_seen_seq` counts as seen nothing, so an actor who has never
    /// opened a conversation with a non-zero `visible` finds it unread — which is
    /// the definition, not a default.
    bool isUnreadIn(const Actor &actor, const ConversationId &conversation, Seq visible) const;

    /// The empty statement of why the last operation failed, or empty if none has.
    /// An empty string is not a diagnosis, so this is only ever set with text.
    QString lastError() const { return m_error; }

private:
    QString m_directory;
    QString m_path;
    QString m_connectionName;
    bool m_open = false;
    /// Mutable because the read methods are `const` and a failed read is still a
    /// failure the caller has to be able to see. `std::nullopt` from `lastSeen`
    /// cannot distinguish "no row" from "could not ask", and collapsing those two
    /// is how a broken query reports a conversation as never-read.
    mutable QString m_error;
};

} // namespace Wave