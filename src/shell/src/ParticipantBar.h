// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QWidget>

#include <optional>

class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

namespace Wave
{

/// Who is in this conversation, and the two operations that change it.
///
/// ## It knows membership and nothing else
///
/// The bar is given `QStringList`s of addresses and is told which of them the local user
/// may remove. It is **not** given roles, and this is deliberate rather than an omission.
///
/// `ConversationSource` documents `participants` as "membership, not roles: the GUI has no
/// authorisation decisions to make". Putting a role on every row would make that untrue in
/// the most expensive way available: a widget that knows who is an owner can start deciding
/// what to offer, and every one of those decisions is a client's opinion about authorisation,
/// which is exactly what `AGENTS.md` reserves to the server.
///
/// So the consequence is accepted plainly: **the bar offers a Remove button on every
/// participant the local user may act on, including one whose removal §3.1 will refuse** —
/// removing the last owner, for instance. The host refuses, and the bar reports the refusal.
/// A button that is sometimes refused is worse than one that is never wrong, and the
/// alternative — hiding it by guessing at roles — is a guess about authorisation made by a
/// widget that has no business making it.
///
/// ## Why it is its own widget
///
/// Not for tidiness. Three things go wrong in a header that holds them inline, and each has
/// cost this project time: a widget created with a visible parent and never shown, a label
/// removed from its layout and not put back, and text measured at a width that is not the one
/// the layout grants. Isolating them behind `setParticipants` means the pane never touches
/// their geometry at all.
class ParticipantBar : public QWidget
{
    Q_OBJECT

public:
    explicit ParticipantBar(QWidget *parent = nullptr);
    ~ParticipantBar() override;

    /// Replaces the shown participants.
    ///
    /// `removable` names the addresses the local user may be offered removal for, which is a
    /// *client-side capability* the window knows from how it was configured — not an
    /// authorisation decision. Passing an address absent from `participants` renders nothing
    /// extra: the list is the truth about who exists, and the capability only says which of
    /// them get a button.
    ///
    /// The whole widget hides itself when `participants` is empty, so an empty wave shows no
    /// participant furniture at all rather than a bare "add somebody" affordance for a
    /// conversation with nobody in it.
    void setParticipants(const QStringList &participants, const QStringList &removable);

    /// The addresses currently shown, in order.
    QStringList participants() const { return m_shown; }

    /// The address in the add field, or nothing when it is empty.
    std::optional<Actor> pendingAddress() const;

    /// Clears the add field. Called after a submission and after a refusal, so a retry does
    /// not require retyping — and so a refusal leaves the address visible for one moment
    /// longer than a success would, which is the direction that helps.
    void clearPending();

    /// Enables or disables both affordances. A read-only pane has no way to change membership
    /// and must say so by being disabled rather than by accepting input and failing.
    void setWritable(bool writable);

Q_SIGNALS:
    /// The user typed an address and asked to add it.
    void addRequested(const Wave::Actor &participant);

    /// The user asked to remove `participant`.
    void removeRequested(const Wave::Actor &participant);

private:
    /// Rebuilds the rows. A rebuild rather than a diff, for the reason `ConversationBody`
    /// gives: the list is short and correctness is cheaper than keeping two things in step.
    void rebuild(const QStringList &removable);

    /// The Add button's enabled state, derived in one place from both conditions.
    void refreshAddEnabled();

    QVBoxLayout *m_layout = nullptr;

    /// The add row, held so `rebuild` can delete it.
    ///
    /// It was not held at first, and that was a real defect: the participant rows live in
    /// `m_rows` and were deleted on every rebuild, but the add row was not, so each re-read
    /// stacked another one into the layout. `findChild` then returned the *oldest* field while
    /// `m_field` pointed at the newest — so typing into the field on screen refreshed a button
    /// nobody could see, and Add stayed disabled. The bar was unusable and every test passed,
    /// because the tests drove `addParticipant` on the pane rather than the button.
    QWidget *m_addRow = nullptr;
    QLineEdit *m_field = nullptr;
    QPushButton *m_add = nullptr;

    /// The rows currently shown, address to row. Rebuilt whole; never mutated in place, so a
    /// removed participant cannot leave a button behind that still names it.
    QHash<QString, QWidget *> m_rows;
    QStringList m_shown;

    /// Whether this bar may change membership at all. Held rather than read back off the
    /// field, because "is the field enabled" and "may this pane write" are different questions
    /// and conflating them lost the read-only case once already.
    bool m_writable = false;
};

} // namespace Wave
