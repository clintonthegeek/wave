// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/ConversationSource.h"
#include "wave/ConversationSearch.h"
#include "wave/ConversationRecovery.h"

#include <QMainWindow>

#include <optional>

// The panes are forward-declared and handed back by pointer. A consumer of the
// shell asks the window for its panes; it does not include them, construct them or
// arrange them itself. That is what keeps "the three panes are wired to the source
// in one place" a property rather than a convention — the accessors are the only
// way in, and the window is what built them.
//
// It also means the pane headers stay private to the shell. Nothing outside this
// library can subclass or reassemble the layout, so a consumer cannot build a
// two-pane window and call it the shell.
class QSplitter;
class QTimer;
class QPushButton;

namespace Wave
{

class ConversationListPane;
class ConversationPane;
class ConversationWriter;
class NavigationPane;
class WaveTransport;
class AttachmentTransfer;

/// Where this client's writes are authoritative. The composition root supplies
/// this presentation fact; the conversation source and model never inspect it.
enum class AuthorityLocation {
    ThisDevice,
    Server,
};

/// The stage-1 shell: navigation left, conversation list and inbox in the middle,
/// the open conversation right.
///
/// ## Why it takes a source rather than making one
///
/// `main.cpp` constructs the source and outlives the window. That keeps
/// construction policy out of the widget layer, and it is what lets `tst_shell`
/// drive the real wiring through a synthetic source — the same path the
/// application uses, rather than a parallel one that only the test can reach.
///
/// A null source is legal and renders the empty state, because "no conversations"
/// is a state and not a failure.
///
/// ## Why a splitter
///
/// Wave's three columns were resizable, and a reader's window size is not knowable
/// at construction. Each pane also keeps a minimum width, so no column can be
/// dragged to an unlabelled sliver.
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    /// Takes a source it does not own. `source` must outlive the window.
    /// Takes a source it does not own. A null source is legal and renders the empty
    /// state, because "no conversations" is a state and not a failure.
    ///
    /// `writer` is the write side (T-104) and may be null, making the window read-only.
    /// It is a *separate* argument from `source` on purpose: they are different seams
    /// with different implementations, and one being absent says nothing about the other.
    /// A read-only client must be able to read a conversation it can write, and a stale
    /// read model must not silently disable editing.
    explicit MainWindow(ConversationSource *source,
                        ConversationWriter *writer = nullptr,
                        QWidget *parent = nullptr);
    ~MainWindow() override;

    /// Who this window submits as, used only to attribute an optimistic block before
    /// the host answers. Optional and never defaulted: a pending block attributed to the
    /// wrong person is worse than one with no name. Without it the committed block still
    /// gets its real author, because that comes from the log.
    void setLocalActor(const Actor &actor);

    /// The authority domain used when the user creates a conversation.
    /// A missing host leaves creation unavailable rather than inventing an
    /// authority identity inside the widget layer.
    void setConversationHost(const Host &host);

    /// Shows connection state from the shared transport seam. `location` is
    /// selected by the composition root and is only used to phrase status.
    void setAuthorityStatusSource(WaveTransport *transport, AuthorityLocation location);
    /// Search capability supplied by the composition root. The shell holds only
    /// the Core seam; it does not know whether the results came from the local
    /// store or an authenticated server session.
    void setSearchSource(ConversationSearch *search);
    /// Local recoverable work stays separate from accepted conversation history.
    void setRecoverySource(ConversationRecovery *recovery);
    /// Optional authenticated file-transfer capability, supplied by the composition root.
    void setAttachmentTransfer(AttachmentTransfer *transfer);

    /// Who this client may offer to remove from a conversation, T-108.
    ///
    /// A capability, not an authorisation decision — see `ConversationPane::setRemovableParticipants`.
    /// The default is the empty list, so a window nobody configured offers no Remove buttons at
    /// all: membership stays something you can *see* rather than something you can change,
    /// until somebody says otherwise.
    void setRemovableParticipants(const QStringList &addresses);
    void setAccountSwitchAvailable(bool available);

    NavigationPane *navigationPane() const { return m_navigation; }
    ConversationListPane *conversationListPane() const { return m_list; }
    ConversationPane *conversationPane() const { return m_conversation; }

    /// The conversation currently open, or nothing.
    std::optional<ConversationId> openConversation() const { return m_open; }

    /// Opens `conversation`, updating both panes. The one place the selection and
    /// the right pane are set together, so they cannot disagree.
    ///
    /// **Writes nothing.** Read state is not touched by opening: Done files a wave away and
    /// advances the cursor, and neither is this. See `onDoneRequested`.
    void openConversationIn(const std::optional<ConversationId> &conversation);

    ConversationSource *source() const { return m_source; }

    /// The status bar's current text. Exposed so a test asserts what the user is
    /// told about what is behind the window, rather than trusting that a message
    /// was posted.
    QString statusText() const;

Q_SIGNALS:
    void switchAccountRequested();

private:
    void buildUi();

    /// T-116: the user pressed Done on the open conversation.
    ///
    /// The window, not the pane, because read state is strictly local (schema §2) and so is the
    /// source's to keep — ADR 0007 keeps the source out of the widget layer, so the pane emits the
    /// gesture rather than performing it.
    ///
    /// The wave stays open. Done files it away; closing it is what selecting something else does.
    void onDoneRequested(const ConversationId &conversation);

    /// T-117: the reader scrubbed, or Play walked, to `seq`. Asks the source for the view at that
    /// sequence and hands it to the pane. The window is the one holding a source, so this is where
    /// the fetch belongs — the pane emits the sequence and nothing else.
    void onPlaybackPositionRequested(const Wave::Seq &seq);
    void onSemanticEventRequested(Wave::SemanticEventKind kind, const Wave::Seq &after);

    void onConversationActivated(const ConversationId &conversation);
    void onSourceChanged();
    void onCreateConversationRequested();
    void updateStatus();
    void submitSearch(const QString &query);
    void openRecoveryDialog();

    ConversationSource *m_source = nullptr;
    ConversationWriter *m_writer = nullptr;
    WaveTransport *m_statusTransport = nullptr;
    ConversationSearch *m_search = nullptr;
    ConversationRecovery *m_recovery = nullptr;
    Actor m_localActor;
    quint64 m_searchGeneration = 0;
    QTimer *m_searchTimer = nullptr;
    QString m_pendingSearchQuery;
    AuthorityLocation m_authorityLocation = AuthorityLocation::ThisDevice;
    QString m_connectionProblemText;
    Host m_conversationHost;
    std::optional<ConversationId> m_pendingCreatedConversation;
    QString m_pendingCreatedTitle;
    QSplitter *m_splitter = nullptr;
    NavigationPane *m_navigation = nullptr;
    ConversationListPane *m_list = nullptr;
    ConversationPane *m_conversation = nullptr;
    QPushButton *m_recoverWorkButton = nullptr;
    std::optional<ConversationId> m_open;
};

} // namespace Wave
