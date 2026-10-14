// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QString>

#include <QWidget>

#include <optional>

class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace Wave
{

class ConversationWriter;

/// The quiet line at the end of the root thread: a text box that commits with Enter.
///
/// A read-only conversation is not a conversation, and T-104 is the smallest operation
/// that changes that: append a block at the end of the root thread.
///
/// ## What it composes
///
/// An `InsertBlock` naming `root` as its parent (§4.5.1: `root` is the *literal* name
/// of the root thread, not a derived one) and no anchor. §4.5 requires exactly one of
/// `parent_thread_id` / `anchor_block_id`, so "the end of the conversation" is
/// expressed by naming the thread and letting the store resolve "at the end" from the
/// thread's contents. No `InsertIntent` is sent: §4.5.2's intent names a *neighbour*,
/// and the end has none.
///
/// ## Why not a menu item
///
/// Because it is a text box at the bottom of the conversation. Wave's contribution was
/// that a conversation was a document you looked at *and modified*, and an action under
/// a menu is the shape of the thing this project is replacing. `AGENTS.md` requires
/// `KStandardAction` where an action exists; there is no standard action for "say
/// something", so none is claimed.
///
/// ## It renders nothing
///
/// The composer owns the input, not the output. It emits `sendRequested(body)` and the
/// pane decides what to show — which is where optimistic rendering belongs, because
/// that is the thing that has to agree with `ConversationBody`'s list. A composer that
/// also kept its own block list would be a second account of what the conversation
/// contains, and the two could disagree.
class ConversationComposer : public QWidget
{
    Q_OBJECT

public:
    /// Takes a writer it does not own; `writer` must outlive this. A null writer is
    /// legal and the composer is read-only rather than broken, because "you cannot write
    /// here" is a state a user should be able to see.
    explicit ConversationComposer(ConversationWriter *writer, QWidget *parent = nullptr);
    ~ConversationComposer() override;

    /// Binds to a conversation, or unbinds with nothing.
    ///
    /// Unbinding *discards* pending text, deliberately: text typed into a conversation
    /// that has closed has nowhere honest to go, and silently appending it to whatever
    /// opens next is how a thought lands in the wrong conversation.
    void setConversation(const std::optional<ConversationId> &conversation);

    /// Gives the composer a writer to send through. Held, not owned; null makes it
    /// read-only.
    ///
    /// A setter rather than a constructor argument because the pane is built before the
    /// window knows what to inject, and because `ConversationPane` owns the binding to
    /// the conversation — the composer's job is the input, not the wiring.
    void setWriter(ConversationWriter *writer);
    ConversationWriter *writer() const { return m_writer; }

    /// The conversation this is bound to, or nothing.
    std::optional<ConversationId> conversation() const { return m_conversation; }

    /// The text currently in the field.
    QString text() const;

    /// Whether there is a conversation, a writer, and text to send.
    ///
    /// Deliberately not `text().isEmpty()`: whitespace-only text is a legitimate thing
    /// to send, and an empty-looking block is a legitimate thing to have seen, so the
    /// decision belongs to whoever asks rather than being baked in here.
    bool isSendable() const;

    /// Emits `sendRequested` if sendable, and clears the field.
    ///
    /// The field is cleared on *request*, not on success: the host answers asynchronously
    /// from stage 2, and a composer that kept the text until the answer would show a
    /// duplicate paragraph for the length of a round trip. The pane owns withdrawal, so
    /// a refusal drops the optimistic block and the text is already gone from here —
    /// which is the honest trade at this stage and the thing T-205 revisits with a
    /// conflict UI.
    ///
    /// Returns false when there was nothing to send.
    bool requestSend();

    /// Puts `text` back into the field and focuses it. For withdrawing a failed
    /// optimistic block without losing what the user wrote.
    void restoreText(const QString &text);

    /// Shows `text` as an inline failure, or clears it with nothing.
    void reportError(const QString &text);
    /// Shows save progress separately from connection state and final errors.
    void reportStatus(const QString &text);
    QString statusText() const;

    /// Whether the view on screen is the conversation's head. The pane drives this from the
    /// same `m_atHead` it hands the playback bar and the body, so all three agree by
    /// construction rather than by being kept in step by hand.
    ///
    /// The composer cannot work this out for itself, and that is the point of being told.
    /// `setConversation(std::nullopt)` looks exactly the same whether no wave is open or a
    /// wave *is* open and this is an earlier state of it, and those two want different
    /// words: the first says "open something", the second says "you are looking at the
    /// past". Guessing "Open a wave to add to it." while a wave is plainly on screen reads as
    /// a bug even though the field is correctly disabled.
    ///
    /// It also gates sending, so a stale id cannot be appended to while a reader is scrubbed
    /// back — the same defence the body and the participant strip take.
    void setAtHead(bool atHead);

    /// The placeholder for the current state: nothing open, open but not writable, or open
    /// but not at its head.
    QString placeholderText() const;

    /// Whether a conversation is open at its head and this has a writer. Off the head there
    /// is nothing to write *to* even when the conversation itself is perfectly writable.
    bool isWritable() const;

    /// The failure text currently shown, or empty.
    QString errorText() const;

Q_SIGNALS:
    /// The user asked to send `body`. The pane appends an optimistic block, calls
    /// `ConversationWriter::appendToRoot`, and withdraws the block if that fails.
    void sendRequested(const QString &body);

protected:
    /// Enter sends; Shift+Enter breaks the line.
    ///
    /// On the *widget's* event filter rather than a signal, because neither
    /// `QPlainTextEdit` nor `QTextEdit` emits `returnPressed` — that is a `QLineEdit`
    /// signal, and using a line edit for a paragraph would have been worse than the
    /// filter. Every other Qt text editor solves this the same way.
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void buildUi();
    void refreshEnabled();

    ConversationWriter *m_writer = nullptr;
    /// T-117: driven by the pane from the same value as the playback bar's. See `setAtHead`.
    bool m_atHead = true;
    std::optional<ConversationId> m_conversation;

    QPlainTextEdit *m_input = nullptr;
    QPushButton *m_send = nullptr;
    QLabel *m_error = nullptr;
    QLabel *m_status = nullptr;
};

} // namespace Wave
