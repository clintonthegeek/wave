// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QHash>
#include <QWidget>

#include <optional>

class QAction;
class QHBoxLayout;
class QLineEdit;
class QMenu;
class QPushButton;
class QToolButton;

namespace Wave
{

/// Who is in this conversation: a face strip, and the two operations that change it.
///
/// ## It is a strip, not a list
///
/// One horizontal row of chips. A chip carries the local part, the full address on hover,
/// and the address's color as a swatch — `participantColor`, the same function the
/// paragraph gutter and T-115's digest use, so a reader learns one color per person across
/// the whole window instead of one per view.
///
/// This replaced a column of full-address rows with a Remove button on each. The column
/// spent the height of the header to say who is here, put a destructive control at the end
/// of every line, and made the one common action — see who this is — require reading an
/// address in full. A face strip is the Wave affordance and it is also simply a better use
/// of the same information.
///
/// ## It knows membership and nothing else
///
/// The bar is given `QStringList`s of addresses and is told which of them the local user
/// may remove. It is **not** given roles, and this is deliberate rather than an omission.
///
/// `ConversationSource` documents `participants` as "membership, not roles: the GUI has no
/// authorisation decisions to make". Putting a role on every chip would make that untrue in
/// the most expensive way available: a widget that knows who is an owner can start deciding
/// what to offer, and every one of those decisions is a client's opinion about authorisation,
/// which is exactly what `AGENTS.md` reserves to the server.
///
/// So the consequence is accepted plainly: **the bar offers Remove on every participant the
/// local user may act on, including one whose removal §3.1 will refuse** — removing the last
/// owner, for instance. The host refuses, and the pane reports the refusal. A button that is
/// sometimes refused is worse than one that is never wrong, and the alternative — hiding it
/// by guessing at roles — is a guess about authorisation made by a widget that has no business
/// making it.
///
/// ## Add is a popover, and it is not a menu
///
/// The add editor is a small panel anchored under the add chip, not a `QMenu` with a line
/// edit in it. Two reasons, and the first one is the load-bearing one:
///
/// - **A dismissed menu throws the typed address away.** The pane has to put a refused
///   address back in front of the user so the mistake can be seen and corrected, and a
///   `QMenu`'s actions are destroyed when it closes. The panel is built once and hidden,
///   so its field outlives every submission.
/// - **A `QMenu::popup()` blocks.** That is right for a menu and wrong for a test: the
///   affordance would be the one thing in this bar that cannot be driven headlessly.
///
/// It is a `Qt::Popup`, so Qt dismisses it when the user clicks elsewhere. That is the
/// whole of its outside-click handling and it is Qt's job, not ours.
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
    /// them get a menu.
    ///
    /// The whole widget hides itself when `participants` is empty, so an empty wave shows no
    /// participant furniture at all rather than a bare "add somebody" affordance for a
    /// conversation with nobody in it.
    void setParticipants(const QStringList &participants, const QStringList &removable);

    /// The addresses currently shown, in order. Full addresses, not what the chips read.
    QStringList participants() const { return m_shown; }

    /// What the chips *display*, in order: the local part of each address.
    ///
    /// Separate from `participants()` because those are two different facts about two
    /// different things. One is who is in the conversation; the other is what a reader can
    /// see without hovering. A caller asserting about the strip has to say which it means,
    /// and the pane's summary line reads this one so that it cannot drift from the chips.
    QStringList renderedLabels() const;

    /// How many chips are on screen. What a reader sees, as distinct from who is a member.
    int chipCount() const { return m_chips.size(); }

    /// The chip for `address`, or nothing when that address is not shown.
    QToolButton *chipFor(const QString &address) const;

    /// Whether this address is offered a Remove. False for an address the window was not
    /// told this client may remove — and also false for one with no menu at all, which is
    /// the same answer from the user's side.
    bool offersRemove(const QString &address) const;

    /// The chip's menu, or nothing. The Remove action is a real `QAction` in here, so a
    /// test triggers *that* rather than calling a method that bypasses the menu.
    QMenu *menuFor(const QString &address) const;

    /// The chip that opens the add editor.
    QToolButton *addChip() const { return m_addChip; }

    /// Whether the add editor is on screen. Separate from whether the bar can add at all:
    /// a read-only bar has an add chip that is disabled rather than absent.
    bool isAddEditorOpen() const;

    /// The add editor's panel, or nothing before it has been built.
    ///
    /// Exposed so a caller can find the field and the button by object name inside it. The
    /// panel is built in the constructor and only shown and hidden, so it is always a child
    /// of this widget — which is what lets a test reach it without a popover having been
    /// opened, and is the same reason the field survives a refusal.
    QWidget *addEditor() const { return m_addPanel; }

    /// Opens the add editor under the add chip, seeded with `address` if given.
    ///
    /// What clicking the add chip does, and what the pane calls to put a refused address
    /// back in front of the user.
    void openAddEditor(const Actor &address = Actor{});

    /// Hides the add editor, leaving whatever is in its field alone.
    ///
    /// Distinct from `clearPending` on purpose. Dismissal is a user cancelling, and a
    /// cancelled add is an address they may well want back; a submission is not, and that is
    /// what `clearPending` is for.
    void closeAddEditor();

    /// The address in the add editor, or nothing when it is empty or there is no editor.
    std::optional<Actor> pendingAddress() const;

    /// Closes the add editor and empties it. Called after a submission and when the
    /// conversation closes; the pane calls it on success.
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
    /// Rebuilds the chips. A rebuild rather than a diff, for the reason `ConversationBody`
    /// gives: the list is short and correctness is cheaper than keeping two things in step.
    void rebuild(const QStringList &removable);

    /// Builds the add chip and the add editor. Once, in the constructor.
    ///
    /// Built once and never rebuilt, which is what makes the stacked-add-row defect of T-108
    /// structurally impossible rather than merely tested against: there is no per-render
    /// window in which a second add row could be created.
    void buildAddAffordance();

    /// The panel's Add button's enabled state, derived in one place from both conditions.
    void refreshSubmitEnabled();

    /// Submits whatever the field holds, and empties it either way.
    ///
    /// Emptied on a refusal as well as on success, because the pane has the address and puts
    /// it back with `openAddEditor` if the host said no. What the field holds *now* is this
    /// submission's address and nothing else; a leftover would make the next Enter send
    /// something the user did not just type.
    void submitPending();

    QHBoxLayout *m_layout = nullptr;

    /// The layout index the add chip sits at, so chips can be inserted in front of it.
    ///
    /// Held rather than recomputed: the index is only known while nothing has been inserted,
    /// and inserting without it is how the add chip ends up in the middle of the strip.
    int m_addIndex = 0;

    /// One chip per shown address, and the Remove action on the ones with a menu.
    ///
    /// Keyed by address, rebuilt whole, and never mutated in place — so a removed
    /// participant cannot leave a chip behind that still names them, and a re-read cannot
    /// leave a chip for somebody who has left.
    QHash<QString, QToolButton *> m_chips;
    QHash<QString, QAction *> m_removeActions;

    /// The add affordance. Not rebuilt, and not part of `m_chips`.
    QToolButton *m_addChip = nullptr;

    /// The popover. A `Qt::Popup` window parented to this widget, so its lifetime is the
    /// bar's while its *visibility* is transient — which is the combination that lets a
    /// refused address still be there.
    QWidget *m_addPanel = nullptr;
    QLineEdit *m_addField = nullptr;
    QPushButton *m_addSubmit = nullptr;

    QStringList m_shown;

    /// Whether this bar may change membership at all. Held rather than read back off the
    /// field, because "is the field enabled" and "may this pane write" are different questions
    /// and conflating them lost the read-only case once already.
    bool m_writable = false;
};

} // namespace Wave