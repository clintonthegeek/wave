// SPDX-License-Identifier: GPL-3.0-or-later
#include "ShellWindow.h"

#include "ConversationComposer.h"
#include "ConversationListModel.h"
#include "ConversationListPane.h"
#include "ConversationPane.h"
#include "NavigationPane.h"

#include "wave/ConversationWriter.h"

#include <KLocalizedString>

#include <QSplitter>
#include <QStatusBar>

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

    connect(m_list, &ConversationListPane::conversationActivated,
            this, &MainWindow::onConversationActivated);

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
    }

    m_list->setSource(m_source);
    onSourceChanged();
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

    // Read state advances on *opening*, and only when the conversation was actually
    // visible. Marking a conversation that came back as not-visible would record a
    // cursor for content this client was never sent, which is precisely the state
    // §6 describes as arising from an ACL change and must not be manufactured.
    if (m_conversation->hasConversation())
        markCurrentConversationRead();
}

void MainWindow::markCurrentConversationRead()
{
    if (!m_source || !m_open)
        return;

    // A failure here is local, disposable and reported by the source's own
    // `lastError()`; the window does not treat it as fatal and does not pretend it
    // succeeded. Nothing else in the shell depends on the cursor having advanced.
    m_source->markRead(*m_open);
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

    // The status bar states what is behind the window rather than implying a
    // connection that does not exist. `describe()` is a diagnostic string: it is
    // printed here and nowhere branched on, which is what WaveTransport.h requires
    // of a `describe()`.
    statusBar()->showMessage(
        m_source ? i18n("%1 wave(s) — %2", m_list->visibleCount(), m_source->describe())
                 : i18n("%1 wave(s) — no source", m_list->visibleCount()));
}

QString MainWindow::statusText() const
{
    return statusBar()->currentMessage();
}

} // namespace Wave
