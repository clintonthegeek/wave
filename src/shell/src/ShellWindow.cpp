// SPDX-License-Identifier: GPL-3.0-or-later
#include "ShellWindow.h"

#include "ConversationComposer.h"
#include "ConversationListModel.h"
#include "ConversationListPane.h"
#include "ConversationPane.h"
#include "NavigationPane.h"

#include "wave/ConversationWriter.h"
#include "wave/WaveTransport.h"

#include <KLocalizedString>

#include <QSplitter>
#include <QStatusBar>
#include <QInputDialog>
#include <QLineEdit>
#include <QTimer>
#include <QPointer>

namespace Wave
{

namespace
{

/// Initial column widths. Wave's proportions were roughly 1 : 1.5 : rest, and the
/// conversation pane is the flexible one because it is the reading surface.
constexpr int NavigationInitialWidth = 190;
constexpr int ListInitialWidth = 300;

/// Minimum widths. Below these a column stops being readable rather than merely
/// small, and a splitter lets a user drag there unless something objects.
constexpr int NavigationMinWidth = 130;
constexpr int ListMinWidth = 200;

QString applicationTitle()
{
    // The dev identity, exactly as Corbomite does it: same application name, a
    // different string, one #ifdef. No user-visible string in the shell is a bare
    // literal.
#ifdef WAVE_DEV_BUILD
    return i18n("Wave [Dev]");
#else
    return i18n("Wave");
#endif
}

} // namespace

MainWindow::MainWindow(ConversationSource *source, ConversationWriter *writer, QWidget *parent)
    : QMainWindow(parent)
    , m_source(source)
    , m_writer(writer)
{
    buildUi();
}

MainWindow::~MainWindow() = default;

void MainWindow::setLocalActor(const Actor &actor)
{
    m_conversation->setLocalActor(actor);
}

void MainWindow::setConversationHost(const Host &host)
{
    m_conversationHost = host;
    m_list->setCanCreateConversation(m_writer && !m_conversationHost.isNull());
}

void MainWindow::setAuthorityStatusSource(WaveTransport *transport, AuthorityLocation location)
{
    if (m_statusTransport)
        disconnect(m_statusTransport, nullptr, this, nullptr);
    m_statusTransport = transport;
    m_authorityLocation = location;
    if (m_statusTransport) {
        connect(m_statusTransport, &WaveTransport::connectionStateChanged, this,
                [this](ConnectionState) { updateStatus(); });
    }
    updateStatus();
}

void MainWindow::setSearchSource(ConversationSearch *search)
{
    m_search = search;
    if (m_searchTimer)
        m_searchTimer->stop();
    submitSearch(m_navigation ? m_navigation->searchText() : QString());
}

void MainWindow::setRemovableParticipants(const QStringList &addresses)
{
    m_conversation->setRemovableParticipants(addresses);
}

void MainWindow::buildUi()
{
    setObjectName(QStringLiteral("shellMainWindow"));
    setWindowTitle(applicationTitle());
    resize(1100, 700);

    m_splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter->setObjectName(QStringLiteral("shellSplitter"));
    // Wave's columns were user-resizable, and nothing about a reader's screen is
    // knowable at construction.
    m_splitter->setChildrenCollapsible(false);

    m_navigation = new NavigationPane(m_splitter);
    m_list = new ConversationListPane(m_splitter);
    // The writer goes to the right pane only. The list and the navigation do not write,
    // and giving them a writer would be a capability they have no reason to hold.
    m_conversation = new ConversationPane(m_splitter);
    m_conversation->setWriter(m_writer);

    // Done is the one gesture that writes read state, and it travels as a signal rather than as
    // a source handed to the pane. See `onDoneRequested`.
    connect(m_conversation, &ConversationPane::doneRequested, this, &MainWindow::onDoneRequested);
    // Playback is the same shape: the pane reports a sequence, the window asks the source for the
    // view at it. T-109 was cancelled because a slider wired from the pane could only replay by
    // reaching past the seam; this is the same gesture with the fetch on this side of it.
    connect(m_conversation, &ConversationPane::playbackPositionRequested,
            this, &MainWindow::onPlaybackPositionRequested);
    connect(m_conversation, &ConversationPane::semanticEventRequested,
            this, &MainWindow::onSemanticEventRequested);
    connect(m_conversation, &ConversationPane::subConversationRequested,
            this, &MainWindow::onConversationActivated);

    m_navigation->setMinimumWidth(NavigationMinWidth);
    m_list->setMinimumWidth(ListMinWidth);
    m_splitter->addWidget(m_navigation);
    m_splitter->addWidget(m_list);
    m_splitter->addWidget(m_conversation);

    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 0);
    // All the extra width goes to the conversation: it is the pane that grows.
    m_splitter->setStretchFactor(2, 1);
    m_splitter->setSizes({NavigationInitialWidth, ListInitialWidth,
                          width() - NavigationInitialWidth - ListInitialWidth});

    setCentralWidget(m_splitter);

    // Navigation drives the list's filter and search; it does not know what either
    // one means. The rule lives in `applyConversationFilter`, so there is one
    // implementation of "which waves are in my inbox".
    connect(m_navigation, &NavigationPane::filterChanged,
            m_list->model(), &ConversationListModel::setFilter);
    connect(m_navigation, &NavigationPane::searchTextChanged,
            m_list->model(), &ConversationListModel::setSearchText);
    connect(m_navigation, &NavigationPane::searchTextChanged,
            this, [this](const QString &query) {
                m_pendingSearchQuery = query;
                if (!m_searchTimer) {
                    m_searchTimer = new QTimer(this);
                    m_searchTimer->setSingleShot(true);
                    m_searchTimer->setInterval(250);
                    connect(m_searchTimer, &QTimer::timeout, this,
                            [this] { submitSearch(m_pendingSearchQuery); });
                }
                m_searchTimer->start();
            });
    connect(m_navigation, &NavigationPane::searchResultActivated, this,
            [this](const ConversationId &conversation, const Seq &seq) {
                openConversationIn(conversation);
                onPlaybackPositionRequested(seq);
            });

    connect(m_list, &ConversationListPane::conversationActivated,
            this, &MainWindow::onConversationActivated);
    connect(m_list, &ConversationListPane::createConversationRequested,
            this, &MainWindow::onCreateConversationRequested);
    if (m_writer) {
        connect(m_writer, &ConversationWriter::submitted, this,
                [this](const ConversationId &conversation) {
                    if (m_pendingCreatedConversation != conversation)
                        return;
                    statusBar()->showMessage(i18n("Created \"%1\".", m_pendingCreatedTitle), 5000);
                    m_pendingCreatedConversation.reset();
                    m_pendingCreatedTitle.clear();
                });
        connect(m_writer, &ConversationWriter::submissionFailed, this,
                [this](const ConversationId &conversation, const QString &reason) {
                    if (m_pendingCreatedConversation != conversation)
                        return;
                    statusBar()->showMessage(i18n("Could not create the Wave: %1", reason), 8000);
                    m_pendingCreatedConversation.reset();
                    m_pendingCreatedTitle.clear();
                });
    }

    // An empty id means the open conversation left the list, or was closed
    // programmatically. The right pane hears about both: a stale right pane beside
    // a fresh list is a bug, not a cosmetic issue.
    connect(m_list, &ConversationListPane::currentConversationChanged, this,
            [this](const std::optional<ConversationId> &conversation) {
                if (!conversation)
                    m_conversation->setConversation(std::nullopt);
            });

    // A null source has no signals to connect to, and every listener here has to
    // cope with the empty state anyway. Guarded rather than asserted: "no source"
    // is a legal construction — the tests use it — and must not be a debug-only
    // surprise.
    if (m_source) {
        connect(m_source, &ConversationSource::conversationsChanged,
                this, &MainWindow::onSourceChanged);
        connect(m_source, &ConversationSource::conversationChanged,
                this, &MainWindow::onSourceChanged);
        connect(m_source, &ConversationSource::pendingChangesChanged,
                this, &MainWindow::updateStatus);
    }

    m_list->setSource(m_source);
    onSourceChanged();
}

void MainWindow::submitSearch(const QString &query)
{
    const quint64 generation = ++m_searchGeneration;
    if (!m_search || query.trimmed().isEmpty()) {
        m_navigation->setSearchResults({});
        return;
    }
    QPointer<MainWindow> guard(this);
    m_search->search(SearchRequest{query, SearchScope::Both, 50, {}},
        [guard, generation](std::optional<SearchPage> page, QString) {
            if (!guard || generation != guard->m_searchGeneration)
                return;
            guard->m_navigation->setSearchResults(page ? page->results : QList<SearchResult>{});
        });
}

void MainWindow::onCreateConversationRequested()
{
    if (!m_writer || m_conversationHost.isNull())
        return;

    bool accepted = false;
    const QString title = QInputDialog::getText(this,
                                                i18n("Create a Wave"),
                                                i18n("Conversation title:"),
                                                QLineEdit::Normal,
                                                QString(),
                                                &accepted);
    if (!accepted)
        return;

    const std::optional<ConversationId> conversation =
        m_writer->createConversation(m_conversationHost, title);
    if (!conversation) {
        statusBar()->showMessage(i18n("Could not create the Wave: %1", m_writer->lastError()));
        return;
    }
    if (m_writer->submission() == ConversationWriter::Submission::InFlight) {
        m_pendingCreatedConversation = *conversation;
        m_pendingCreatedTitle = title;
        statusBar()->showMessage(i18n("Creating the Wave…"));
    } else if (m_writer->submission() == ConversationWriter::Submission::Applied) {
        statusBar()->showMessage(i18n("Created \"%1\".", title), 5000);
    } else if (m_writer->submission() == ConversationWriter::Submission::Failed
             || m_writer->submission() == ConversationWriter::Submission::Refused)
        statusBar()->showMessage(i18n("Could not create the Wave: %1", m_writer->lastError()));
}

void MainWindow::onPlaybackPositionRequested(const Seq &seq)
{
    if (!m_source || !m_open)
        return;

    // §9.2 through the seam. The window asks; it does not fold, and it has no way to: `m_source`
    // is a `ConversationSource` and the events are behind it. A window that reached past this to
    // the store would be ADR 0007's exact failure, and T-109 is the commit that would have done
    // it.
    const std::optional<ConversationView> view = m_source->conversation(*m_open, seq);
    if (!view.has_value()) {
        // §3.1's answer. Not an error and not something to invent content for: a conversation
        // this actor may not see has no views at any sequence.
        m_conversation->setConversation(std::nullopt);
        return;
    }

    // The one renderer. `ConversationBody` renders whatever view it is handed, so a scrubbed view
    // and the head go through the same code — which is what makes "the same document, earlier"
    // true rather than merely intended.
    m_conversation->setConversation(view);
}

void MainWindow::onSemanticEventRequested(SemanticEventKind kind, const Seq &after)
{
    if (!m_source || !m_open)
        return;
    const auto result = m_source->nextSemanticEvent(*m_open, after, kind);
    if (!result)
        return;
    onPlaybackPositionRequested(result->match.value_or(result->authorizedHead));
}

void MainWindow::onDoneRequested(const ConversationId &conversation)
{
    if (!m_source || conversation.isNull())
        return;

    // The window is where this goes, not the pane. Filing a wave away is a fact about *this
    // device* and this actor — schema §2 says read state is strictly local and never in the log —
    // so it belongs to the source, and ADR 0007 keeps the source out of the widget layer. The
    // pane emits the gesture; the window performs it.
    //
    // A failure is local and disposable. The seam offers `describe()` and not `lastError()` —
    // deliberately, since a diagnostic string is for logs and nothing above the seam may branch
    // on it — so this logs what the source says about itself and moves on. It does not fall back
    // to `markRead`, which would half-do it: an archive flag without the cursor is a wave that
    // has left the Inbox and still nags.
    //
    // The wave stays open afterwards. Done files it away; it does not close it, and closing is
    // what a user does by selecting something else.
    if (!m_source->markDone(conversation))
        qWarning().noquote() << QStringLiteral("wave: could not file '%1' away: %2")
                                    .arg(conversation.value, m_source->describe());

    // Re-read the open wave so the header stops offering Done on a wave that is already filed.
    // The list rebuilds itself through `conversationsChanged`; the header has no such signal, and
    // asking the source again is cheaper than inventing one.
    if (m_open && *m_open == conversation)
        m_conversation->setConversation(m_source->conversation(conversation));
}

void MainWindow::onConversationActivated(const ConversationId &conversation)
{
    // A null id is how the middle pane says "nothing is open", not a conversation
    // whose id happens to be empty. §4.1's ids are `<32 hex>@<host>`, so an empty
    // string was never a legal id and cannot be confused with one.
    //
    // Built as one optional rather than a conditional over `std::nullopt`, because
    // `nullopt_t` and `optional<ConversationId>` have no common type and the
    // ternary would silently pick one.
    std::optional<ConversationId> opened;
    if (!conversation.isNull())
        opened = conversation;

    openConversationIn(opened);
}

void MainWindow::openConversationIn(const std::optional<ConversationId> &conversation)
{
    m_open = conversation;

    // One place sets both panes, so the highlighted row and the displayed
    // conversation are the same fact by construction. Note the order: the list
    // first, so that if it decides the conversation is not in the list any more,
    // its own clearing is the last word.
    m_list->setCurrentConversation(m_open);

    if (!m_open) {
        m_conversation->setConversation(std::nullopt);
        return;
    }

    // §3.1's answer for a non-participant is "not visible", and it arrives here as
    // an empty optional. The pane shows its empty state rather than an error,
    // because the conversation's existence is exactly what must not be revealed.
    m_conversation->setConversation(m_source ? m_source->conversation(*m_open)
                                             : std::nullopt);

    // **Nothing is written here.** No `markRead`, no `markDone`.
    //
    // The old line was `markCurrentConversationRead()`, and it was defensible at the time: §6
    // defines unread against a cursor, and advancing it on open is what "I have read this"
    // means. What it also meant, combined with the Inbox filter being `unread`, was that
    // **reading a wave removed it from the Inbox** — the list changed under you as you scanned
    // it, and a wave you had just opened took two clicks to reopen. ADR 0008 splits the two
    // facts: Done files a wave away and advances the cursor, and opening does neither. Read
    // state is paint on a digest line; the Inbox is a list you curate.
    //
    // §3.1's rule still holds and is now the only reason this function needs no guard: the view
    // above came back empty for a conversation this actor may not see, and the pane shows its
    // empty state. Nothing was recorded either way.
}

void MainWindow::onSourceChanged()
{
    // The open conversation's content may have changed underneath us — a new block,
    // an edited body, a renamed wave, a participant change. Re-reading is cheap and
    // is what keeps the right pane from showing a stale view of a conversation that
    // is still on screen.
    //
    // Deliberately does **not** re-mark it read. Activity arriving for a
    // conversation you already have open is exactly what §6 counts as news, and
    // re-advancing here would make an open conversation permanently "read" while it
    // is being written to. T-110's test is the one that pins that.
    if (m_open)
        m_conversation->setConversation(m_source ? m_source->conversation(*m_open)
                                                 : std::nullopt);

    updateStatus();
}

void MainWindow::updateStatus()
{
    QString authority;
    if (!m_statusTransport) {
        authority = i18n("Connection status unavailable");
    } else if (m_authorityLocation == AuthorityLocation::ThisDevice) {
        authority = m_statusTransport->connectionState() == ConnectionState::Online
            ? i18n("Available on this device")
            : i18n("Unavailable on this device");
    } else {
        switch (m_statusTransport->connectionState()) {
        case ConnectionState::Offline:
            authority = i18n("WebSocket: disconnected");
            break;
        case ConnectionState::Connecting:
            authority = i18n("WebSocket: connecting…");
            break;
        case ConnectionState::Online:
            authority = i18n("WebSocket: connected");
            break;
        case ConnectionState::Suspended:
            authority = i18n("WebSocket session suspended");
            break;
        }
    }

    const QString cacheDiagnostic = m_source ? m_source->describe() : i18n("no local cache");
    QString message = i18n("%1 wave(s) — %2 — %3", m_list->visibleCount(), authority,
                           cacheDiagnostic);
    if (m_source) {
        const std::optional<int> pending = m_source->pendingOperationCount();
        if (!pending.has_value()) {
            message += i18n(" — pending changes unavailable");
        } else if (*pending == 1) {
            message += i18n(" — 1 change waiting to sync");
        } else if (*pending > 1) {
            message += i18n(" — %1 changes waiting to sync", *pending);
        }
    }
    statusBar()->showMessage(message);
}

QString MainWindow::statusText() const
{
    return statusBar()->currentMessage();
}

} // namespace Wave
