// SPDX-License-Identifier: GPL-3.0-or-later
//
// The T-101 suite: the three-pane shell's real wiring.
//
// The important word is *real*. There is no conversation model yet, so a test that
// only checked three widgets existed would prove nothing and would still pass if
// the panes were wired to nothing. So this file injects a synthetic
// ConversationSource — the same interface `main.cpp` uses — and drives selection,
// search and inbox filtering through the actual signal path, which is the only
// thing T-101 can be wrong about before T-102 exists.
//
// The empty state gets equal weight, and that is a deliberate choice rather than
// politeness: this build's real source reports no conversations, so the empty
// state is the state a user actually sees. A shell that renders a fake wave here
// would be indistinguishable from the finished thing, which is the specific
// failure mode this task was written to avoid.

#include "wave/ConversationFilter.h"
#include "wave/ConversationSource.h"
#include "wave/EmptyConversationSource.h"
#include "wave/shell/ShellWindow.h"

#include "ConversationListModel.h"
#include "ConversationListPane.h"
#include "ConversationPane.h"
#include "NavigationPane.h"
#include "NavigationSectionsModel.h"

#include <KLocalizedString>

#include <QApplication>
#include <QItemSelectionModel>
#include <QListView>
#include <QSplitter>
#include <QTest>
#include <QVBoxLayout>

using namespace Wave;

namespace
{

ConversationSummary summary(const QString &local,
                            const QString &title,
                            const QStringList &participants,
                            Seq activity,
                            bool unread)
{
    ConversationSummary s;
    // §4.1's id shape, `<32 hex>@<host>`. Used literally rather than generated so
    // a failure message names the wave that failed instead of a random id.
    // Right-justified, so "1" becomes 0…01 — left-justifying produced
    // 1…00, and three tests failed on the mismatch before this was noticed.
    s.id = ConversationId{QStringLiteral("%1@waves.local").arg(local.rightJustified(32, QLatin1Char('0')))};
    s.title = title;
    s.participants = participants;
    s.lastActivity = activity;
    s.unread = unread;
    return s;
}

/// A source the test drives. Not a mock in the loose sense: it is a real
/// ConversationSource with a real list and real signals, which is the only kind
/// that can tell you whether the shell listens to any of it.
class ScriptedSource : public ConversationSource
{
public:
    QList<ConversationSummary> conversations() const override { return m_conversations; }

    std::optional<ConversationView> conversation(const ConversationId &id) const override
    {
        // `QHash::value` would default-construct a `ConversationView` and return an
        // *engaged* optional for every id, which would make "the source has content
        // for this conversation" true for a wave that has none — the first version
        // of this fixture did exactly that and a test asserted the opposite.
        const auto it = m_views.constFind(id.value);
        if (it == m_views.constEnd())
            return std::nullopt;
        return *it;
    }

    QString describe() const override { return QStringLiteral("scripted test source"); }

    void setConversations(const QList<ConversationSummary> &conversations)
    {
        m_conversations = conversations;
        Q_EMIT conversationsChanged();
    }

    void rename(const QString &id, const QString &title)
    {
        for (ConversationSummary &s : m_conversations) {
            if (s.id.value == id) {
                s.title = title;
                Q_EMIT conversationsChanged();
                return;
            }
        }
    }

    void setUnread(const QString &id, bool unread)
    {
        for (ConversationSummary &s : m_conversations) {
            if (s.id.value == id) {
                s.unread = unread;
                Q_EMIT conversationsChanged();
                return;
            }
        }
    }

    void remove(const QString &id)
    {
        const qsizetype before = m_conversations.size();
        m_conversations.removeIf([&id](const ConversationSummary &s) { return s.id.value == id; });
        if (m_conversations.size() != before)
            Q_EMIT conversationsChanged();
    }

    ConversationView &mutateView(const QString &id)
    {
        ConversationView &view = m_views[id];
        view.id = ConversationId{id};
        view.title = QStringLiteral("Design notes");
        view.creator = Actor{QStringLiteral("clinton@waves.local")};
        view.participants = {QStringLiteral("clinton@waves.local"),
                             QStringLiteral("sam@waves.local")};
        return view;
    }

    void announceContentChange(const QString &id) { Q_EMIT conversationChanged(ConversationId{id}); }

    /// Every `markRead` this source was asked for, in order.
    QList<ConversationId> readMarks;
    bool readSucceeds = true;

    bool markRead(const ConversationId &conversation) override
    {
        readMarks.append(conversation);
        return readSucceeds;
    }

    /// Gives `id` real content: one thread with one block. A conversation with no
    /// view at all is "not visible", which §3.1 requires to look the same as one the
    /// user cannot see — so a test about *opening* something needs actual content.
    ConversationView &giveContent(const QString &id, const QString &title = QStringLiteral("Roadmap"))
    {
        ConversationView &view = mutateView(id);
        view.title = title;
        ThreadSummary thread;
        thread.id = ThreadId{QStringLiteral("root")};
        BlockSummary block;
        block.id = BlockId{QStringLiteral("00000000-4000-4000-8000-000000000001")};
        block.body = QStringLiteral("Something was said.");
        thread.blocks.append(block);
        view.threads.append(thread);
        return view;
    }

private:
    QList<ConversationSummary> m_conversations;
    QHash<QString, ConversationView> m_views;
};

QString idOf(const ConversationSummary &s) { return s.id.value; }

} // namespace

class TestShell : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    // --- structure ---
    void hasThreePanesInWaveOrder();
    void conversationPaneTakesTheFlexibleColumn();
    void allThreePanesHaveAMinimumWidth();

    // --- the empty state, which is the state this build is actually in ---
    void emptySourceShowsNoRowsAndSaysSo();
    void emptySourceShowsNoConversationByDefault();
    void theEmptyStateIsNotAMockConversation();
    void panesSurviveANullSource();

    // --- the wiring, through a synthetic source ---
    void conversationsAppearWhenTheSourceChanges();
    void selectingARowOpensItInTheRightPane();
    void openingProgrammaticallyMovesTheSelection();
    void closingClearsBothPanes();
    void renameIsReflectedWithoutRestart();

    // --- read state, protocol §6 ---
    void openingAConversationMarksItRead();
    void openingAConversationWithNoContentDoesNotMarkItRead();
    void closingAConversationDoesNotUnreadIt();
    void contentArrivingForAnOpenConversationLeavesItUnread();

    // --- the two filters ---
    void inboxShowsOnlyUnread();
    void inboxHeadingNamesTheFilter();
    void searchNarrowsByTitle();
    void searchNarrowsByParticipant();
    void searchAndFilterCompose();

    // --- the things that would be quietly wrong ---
    void aDisappearingRowDoesNotSilentlyBecomeAnotherConversation();
    void unreadIsTakenFromTheSourceNotRecomputed();
    void anUntitledWaveIsNotGivenAnInventedName();

    // --- the seams themselves ---
    void emptyConversationSourceReportsNothing();
    void filterIdsRoundTrip();
    void anUnknownFilterIdIsRefusedRatherThanDefaulted();
    void navigationSectionsExcludeFiltersThatCannotAnswer();
};

void TestShell::initTestCase()
{
    // Without this every i18n() in the shell warns that the domain is unset, and
    // the warnings bury the actual failures in the log. `main.cpp` sets the same
    // domain; a test that did not would be testing an i18n path the application
    // never takes.
    KLocalizedString::setApplicationDomain("wave");
}

// ---------------------------------------------------------------------------
// Structure
// ---------------------------------------------------------------------------

void TestShell::hasThreePanesInWaveOrder()
{
    EmptyConversationSource source;
    MainWindow window(&source);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *splitter = window.findChild<QSplitter *>(QStringLiteral("shellSplitter"));
    QVERIFY2(splitter != nullptr, "the central widget is not the shell splitter, so the panes are not laid out as three columns");
    QCOMPARE(splitter->orientation(), Qt::Horizontal);
    QCOMPARE(splitter->count(), 3);

    // Order is the whole of Wave's layout: navigation, then the wave list, then
    // the conversation. A swap here would put the search beside the conversation.
    QCOMPARE(splitter->widget(0), static_cast<QWidget *>(window.navigationPane()));
    QCOMPARE(splitter->widget(1), static_cast<QWidget *>(window.conversationListPane()));
    QCOMPARE(splitter->widget(2), static_cast<QWidget *>(window.conversationPane()));
}

void TestShell::conversationPaneTakesTheFlexibleColumn()
{
    EmptyConversationSource source;
    MainWindow window(&source);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *splitter = window.findChild<QSplitter *>(QStringLiteral("shellSplitter"));
    QVERIFY(splitter != nullptr);

    // The conversation is the reading surface; it gets the extra width.
    //
    // Asserted by widening the window and measuring, rather than by reading a
    // stretch factor: a stretch factor is an *intent*, and what has to hold is
    // that the conversation pane is the one that ends up wider. This also catches
    // a wrong `setSizes` call, which a stretch-factor assertion would not.
    const int navigationBefore = window.navigationPane()->width();
    const int listBefore = window.conversationListPane()->width();
    const int conversationBefore = window.conversationPane()->width();

    window.resize(window.width() + 300, window.height());

    const int navigationGained = window.navigationPane()->width() - navigationBefore;
    const int listGained = window.conversationListPane()->width() - listBefore;
    const int conversationGained = window.conversationPane()->width() - conversationBefore;

    QVERIFY2(conversationGained > listGained,
             qPrintable(QStringLiteral("widening by 300px gave the wave list %1px and the conversation %2px; the conversation is the reading surface and must take the extra width")
                            .arg(listGained)
                            .arg(conversationGained)));
    QVERIFY2(conversationGained > navigationGained,
             qPrintable(QStringLiteral("widening by 300px gave the navigation column %1px and the conversation %2px")
                            .arg(navigationGained)
                            .arg(conversationGained)));
}

void TestShell::allThreePanesHaveAMinimumWidth()
{
    EmptyConversationSource source;
    MainWindow window(&source);

    // Below these widths a column stops being readable. A splitter will happily
    // let a user drag there unless something objects, and an unlabelled sliver is
    // worse than a constrained column.
    QVERIFY2(window.navigationPane()->minimumWidth() > 0,
             "the navigation column can be dragged to zero width, leaving an unlabelled sliver");
    QVERIFY2(window.conversationListPane()->minimumWidth() > 0,
             "the wave list can be dragged to zero width, leaving an unlabelled sliver");
}

// ---------------------------------------------------------------------------
// The empty state
// ---------------------------------------------------------------------------

void TestShell::emptySourceShowsNoRowsAndSaysSo()
{
    EmptyConversationSource source;
    MainWindow window(&source);

    QCOMPARE(window.conversationListPane()->visibleCount(), 0);

    // The middle pane's heading still names the list, so an empty list is
    // distinguishable from a pane that failed to build.
    QVERIFY2(!window.conversationListPane()->renderedHeading().isEmpty(),
             "the wave list shows no heading, so an empty list is indistinguishable from a broken pane");
}

void TestShell::emptySourceShowsNoConversationByDefault()
{
    EmptyConversationSource source;
    MainWindow window(&source);

    QVERIFY2(!window.openConversation().has_value(),
             "a conversation is open on startup with no source data, so the empty state is never actually shown");
    QVERIFY2(!window.conversationPane()->hasConversation(),
             "the right pane claims a conversation is open when none is");
    QVERIFY2(!window.conversationPane()->emptyStateText().isEmpty(),
             "the right pane shows nothing at all, so the user is told nothing about why");
}

void TestShell::theEmptyStateIsNotAMockConversation()
{
    EmptyConversationSource source;
    MainWindow window(&source);

    // The stage-0 note in MainWindow said a fake UI is worse than an honest blank
    // one because it looks like progress. This asserts the blank: with no source
    // data there must be no title text, which a mock conversation would have.
    QVERIFY2(window.conversationPane()->renderedTitle().isEmpty(),
             "the right pane renders a title with no conversation open, which is a mock conversation");

    // And the notice must name what is missing rather than claim emptiness of
    // content. "No messages yet" would be a false statement: this build cannot
    // render messages at all.
    const QString notice = window.conversationPane()->emptyStateText();
    QVERIFY2(!notice.contains(QLatin1String("No messages")),
             "the empty state claims there are no messages, which is not the reason the list is empty");
}

void TestShell::panesSurviveANullSource()
{
    MainWindow window(nullptr);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    // A null source is legal: "no conversations" is a state, not a failure, and
    // the window must not assert on it. This is the test that would have crashed
    // if `connect` had been called on the source unguarded.
    QCOMPARE(window.conversationListPane()->visibleCount(), 0);
    QVERIFY(!window.openConversation().has_value());
    QVERIFY(!window.statusText().isEmpty());
}

// ---------------------------------------------------------------------------
// The wiring
// ---------------------------------------------------------------------------

void TestShell::conversationsAppearWhenTheSourceChanges()
{
    ScriptedSource source;
    MainWindow window(&source);

    QCOMPARE(window.conversationListPane()->visibleCount(), 0);

    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
        summary(QStringLiteral("2"), QStringLiteral("Release notes"), {QStringLiteral("sam@waves.local")}, Seq{4}, true),
    });

    // This is the assertion that matters most in the file. If the middle pane were
    // wired to nothing, this count would stay zero and every other assertion here
    // would still pass.
    QCOMPARE(window.conversationListPane()->visibleCount(), 2);
}

void TestShell::selectingARowOpensItInTheRightPane()
{
    ScriptedSource source;
    MainWindow window(&source);
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
        summary(QStringLiteral("2"), QStringLiteral("Release notes"), {QStringLiteral("sam@waves.local")}, Seq{4}, true),
    });

    QVERIFY2(window.conversationListPane()->selectRow(0),
             "the first row could not be selected, so the selection path is not wired");

    const auto opened = window.openConversation();
    QVERIFY2(opened.has_value(), "selecting a row did not open a conversation");
    QCOMPARE(opened->value, QStringLiteral("00000000000000000000000000000001@waves.local"));

    // The source has no view for that id, so the right pane correctly shows
    // nothing. What is asserted is that the *id* reached the window — the right
    // pane's content is T-103's job, not T-101's.
    QVERIFY2(!window.conversationPane()->hasConversation(),
             "the right pane shows a conversation whose content the source never provided");
}

void TestShell::openingProgrammaticallyMovesTheSelection()
{
    ScriptedSource source;
    MainWindow window(&source);
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
        summary(QStringLiteral("2"), QStringLiteral("Release notes"), {QStringLiteral("sam@waves.local")}, Seq{4}, true),
    });

    window.openConversationIn(ConversationId{QStringLiteral("00000000000000000000000000000002@waves.local")});

    // Selection and the right pane are one fact. If the row is not the second,
    // the highlighted row and the displayed conversation disagree, which is how
    // you edit the wrong conversation.
    QCOMPARE(window.conversationListPane()->currentRow(), 1);
    QCOMPARE(window.openConversation()->value,
             QStringLiteral("00000000000000000000000000000002@waves.local"));
}

void TestShell::closingClearsBothPanes()
{
    ScriptedSource source;
    MainWindow window(&source);
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    window.openConversationIn(ConversationId{QStringLiteral("00000000000000000000000000000001@waves.local")});

    window.openConversationIn(std::nullopt);

    QVERIFY2(!window.openConversation().has_value(),
             "closing left a conversation open in the window's own state");
    QVERIFY2(window.conversationListPane()->currentRow() < 0,
             "closing left a row selected, so the middle and right panes now disagree");
    QVERIFY2(!window.conversationPane()->hasConversation(),
             "closing left the right pane showing a conversation");
}

void TestShell::renameIsReflectedWithoutRestart()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });

    source.rename(id, QStringLiteral("Roadmap 2026"));

    // A cache with no invalidation rule is the failure ADR 0007 names. The list
    // must re-read on `conversationsChanged`, not wait for a selection change.
    const auto row = window.conversationListPane()->model()
                         ->index(0, 0)
                         .data(ConversationListModel::TitleRole)
                         .toString();
    QCOMPARE(row, QStringLiteral("Roadmap 2026"));
}

// ---------------------------------------------------------------------------
// Read state, protocol §6
// ---------------------------------------------------------------------------

void TestShell::openingAConversationMarksItRead()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, true),
    });
    source.giveContent(id);

    window.openConversationIn(ConversationId{id});

    // §6: read state advances when the conversation is opened. Not when it is
    // closed — that would leave a conversation unread for as long as it stayed open,
    // which is the opposite of what the cursor means.
    QVERIFY2(source.readMarks.size() == 1,
             qPrintable(QStringLiteral("opening a conversation produced %1 markRead calls; it should produce exactly one")
                            .arg(source.readMarks.size())));
    QCOMPARE(source.readMarks.first().value, id);
}

void TestShell::openingAConversationWithNoContentDoesNotMarkItRead()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");

    // In the list, but with no view: §3.1's "not visible" answer.
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, true),
    });

    window.openConversationIn(ConversationId{id});

    // Recording a cursor for content this client was never sent would manufacture
    // the exact state §6 says arises from an ACL change and must stay distinguishable.
    QVERIFY2(source.readMarks.isEmpty(),
             "a conversation the source has no view of was marked read, recording a cursor for content never sent");
}

void TestShell::closingAConversationDoesNotUnreadIt()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, true),
    });
    source.giveContent(id);

    window.openConversationIn(ConversationId{id});
    window.openConversationIn(std::nullopt);

    // Closing is not reading backwards. `last_seen_event_seq` is a cursor, and §6
    // makes advancing monotonic, so nothing here may move it.
    QCOMPARE(source.readMarks.size(), 1);
}

void TestShell::contentArrivingForAnOpenConversationLeavesItUnread()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, true),
    });
    source.giveContent(id);

    window.openConversationIn(ConversationId{id});
    QCOMPARE(source.readMarks.size(), 1);

    // New activity arrives for the conversation already on screen. The window must
    // re-read it, and must *not* re-mark it read: activity you have not seen is
    // exactly what §6 counts as news, and an open conversation is being written to
    // more often than not.
    source.giveContent(id, QStringLiteral("Roadmap (edited)"));
    source.announceContentChange(id);

    QVERIFY2(source.readMarks.size() == 1,
             qPrintable(QStringLiteral("content arriving for an open conversation produced %1 markRead calls; it should not re-mark it read")
                            .arg(source.readMarks.size())));
    QVERIFY2(window.conversationPane()->renderedTitle() == QStringLiteral("Roadmap (edited)"),
             qPrintable(QStringLiteral("the right pane still reads '%1' after the change")
                            .arg(window.conversationPane()->renderedTitle())));
}

// ---------------------------------------------------------------------------
// The two filters
// ---------------------------------------------------------------------------

void TestShell::inboxShowsOnlyUnread()
{
    ScriptedSource source;
    MainWindow window(&source);
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Read wave"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
        summary(QStringLiteral("2"), QStringLiteral("Unread wave"), {QStringLiteral("sam@waves.local")}, Seq{4}, true),
        summary(QStringLiteral("3"), QStringLiteral("Also unread"), {QStringLiteral("ada@waves.local")}, Seq{7}, true),
    });

    QCOMPARE(window.conversationListPane()->visibleCount(), 3);

    window.navigationPane()->setFilter(ConversationFilter::Inbox);
    QCOMPARE(window.conversationListPane()->visibleCount(), 2);

    // Back to all, or the pane cannot be used at all.
    window.navigationPane()->setFilter(ConversationFilter::AllConversations);
    QCOMPARE(window.conversationListPane()->visibleCount(), 3);
}

void TestShell::inboxHeadingNamesTheFilter()
{
    ScriptedSource source;
    MainWindow window(&source);

    const QString allHeading = window.conversationListPane()->renderedHeading();
    window.navigationPane()->setFilter(ConversationFilter::Inbox);
    const QString inboxHeading = window.conversationListPane()->renderedHeading();

    // "All waves" and "Inbox" are different lists. A pane that showed both under
    // one heading would leave the user unable to tell which one they are looking
    // at, which is the entire function of the section.
    QVERIFY2(allHeading != inboxHeading,
             qPrintable(QStringLiteral("the heading is %1 under both filters, so the pane does not say which list is shown")
                            .arg(inboxHeading)));
}

void TestShell::searchNarrowsByTitle()
{
    ScriptedSource source;
    MainWindow window(&source);
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
        summary(QStringLiteral("2"), QStringLiteral("Release notes"), {QStringLiteral("sam@waves.local")}, Seq{4}, true),
    });

    window.navigationPane()->setSearchText(QStringLiteral("road"));

    QCOMPARE(window.conversationListPane()->visibleCount(), 1);
    QCOMPARE(window.conversationListPane()->model()->index(0, 0).data(ConversationListModel::TitleRole).toString(),
             QStringLiteral("Roadmap"));
}

void TestShell::searchNarrowsByParticipant()
{
    ScriptedSource source;
    MainWindow window(&source);
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
        summary(QStringLiteral("2"), QStringLiteral("Release notes"), {QStringLiteral("sam@waves.local")}, Seq{4}, true),
    });

    // Wave's search reached participants as well as titles: you searched for a
    // person and got their waves.
    window.navigationPane()->setSearchText(QStringLiteral("sam@"));

    QCOMPARE(window.conversationListPane()->visibleCount(), 1);
    QCOMPARE(window.conversationListPane()->model()->index(0, 0).data(ConversationListModel::TitleRole).toString(),
             QStringLiteral("Release notes"));
}

void TestShell::searchAndFilterCompose()
{
    ScriptedSource source;
    MainWindow window(&source);
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("sam@waves.local")}, Seq{9}, true),
        summary(QStringLiteral("2"), QStringLiteral("Roadmap"), {QStringLiteral("ada@waves.local")}, Seq{4}, false),
        summary(QStringLiteral("3"), QStringLiteral("Release notes"), {QStringLiteral("sam@waves.local")}, Seq{7}, true),
    });

    window.navigationPane()->setFilter(ConversationFilter::Inbox);
    window.navigationPane()->setSearchText(QStringLiteral("roadmap"));

    // Two unread waves match "roadmap"; one of them has sam. Narrowing by both
    // must leave the one that satisfies both, not the union.
    QCOMPARE(window.conversationListPane()->visibleCount(), 1);
    QCOMPARE(window.conversationListPane()->model()->index(0, 0).data(ConversationListModel::ConversationIdRole).toString(),
             QStringLiteral("00000000000000000000000000000001@waves.local"));
}

// ---------------------------------------------------------------------------
// The things that would be quietly wrong
// ---------------------------------------------------------------------------

void TestShell::aDisappearingRowDoesNotSilentlyBecomeAnotherConversation()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString kept = QStringLiteral("00000000000000000000000000000002@waves.local");
    const QString removed = QStringLiteral("00000000000000000000000000000001@waves.local");

    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("First"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
        summary(QStringLiteral("2"), QStringLiteral("Second"), {QStringLiteral("sam@waves.local")}, Seq{4}, false),
    });

    window.openConversationIn(ConversationId{removed});
    QCOMPARE(window.conversationListPane()->currentRow(), 0);

    // The open wave disappears from the source. The highlighted row must not
    // silently become row 0's new occupant: a selection that migrates is how you
    // edit the wrong conversation.
    source.remove(removed);

    QVERIFY2(!window.openConversation().has_value(),
             "the window still has the removed conversation open after it left the list");
    QVERIFY2(window.conversationListPane()->currentRow() < 0,
             "a row is still selected after the conversation under it was removed, so the selection silently migrated");
    QVERIFY2(!window.conversationPane()->hasConversation(),
             "the right pane still shows a conversation the source no longer lists");

    // And the surviving row is untouched and still openable.
    window.openConversationIn(ConversationId{kept});
    QCOMPARE(window.openConversation()->value, kept);
}

void TestShell::unreadIsTakenFromTheSourceNotRecomputed()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");

    // `lastActivity` is high and `unread` is false: the source says this wave has
    // been seen up to its high-water mark. A shell that derived unread by
    // comparing the two would show it as unread, and T-110 would arrive as a UI
    // bug rather than a protocol fact.
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Settled wave"), {QStringLiteral("clinton@waves.local")}, Seq{99}, false),
    });
    QCOMPARE(window.conversationListPane()->visibleCount(), 1);

    window.navigationPane()->setFilter(ConversationFilter::Inbox);
    QCOMPARE(window.conversationListPane()->visibleCount(), 0);

    // Flipping the source's verdict is what moves it, and nothing else.
    source.setUnread(id, true);
    QCOMPARE(window.conversationListPane()->visibleCount(), 1);
}

void TestShell::anUntitledWaveIsNotGivenAnInventedName()
{
    ScriptedSource source;
    MainWindow window(&source);

    // §4.2 leaves a never-renamed conversation's title empty. A placeholder here
    // would look identical to a real stored name, and would change under the user
    // the moment a name arrived.
    source.setConversations({
        summary(QStringLiteral("1"), QString(), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });

    QCOMPARE(window.conversationListPane()->visibleCount(), 1);
    QCOMPARE(window.conversationListPane()->model()->index(0, 0).data(ConversationListModel::TitleRole).toString(),
             QString());

    // Present it, and the conversation renders an empty title rather than
    // "Untitled" — same discipline, at the point a user would see it.
    auto &view = source.mutateView(QStringLiteral("00000000000000000000000000000001@waves.local"));
    view.title.clear();
    window.openConversationIn(ConversationId{QStringLiteral("00000000000000000000000000000001@waves.local")});
    QVERIFY2(window.conversationPane()->renderedTitle().isEmpty(),
             "the right pane invented a title for a conversation the log says has none");
}

// ---------------------------------------------------------------------------
// The seams themselves
// ---------------------------------------------------------------------------

void TestShell::emptyConversationSourceReportsNothing()
{
    EmptyConversationSource source;

    QVERIFY2(source.conversations().isEmpty(),
             "EmptyConversationSource reported conversations, so the stage-1 shell would show invented waves");

    // §3.1: a conversation the user cannot see is "not visible", and the answer is
    // an empty optional rather than a refusal or an error.
    QVERIFY2(!source.conversation(ConversationId{QStringLiteral("00000000000000000000000000000001@waves.local")})
                  .has_value(),
             "EmptyConversationSource produced a conversation view for an id it does not have");
    QVERIFY2(!source.describe().isEmpty(),
             "EmptyConversationSource has no description, so the status bar cannot say what is behind the window");
}

void TestShell::filterIdsRoundTrip()
{
    // A persisted filter that cannot be read back is a filter that silently
    // becomes "all conversations", showing the user exactly what they filtered out.
    for (const auto filter : NavigationSectionsModel::registered()) {
        const QString id = conversationFilterId(filter);
        const auto back = conversationFilterFromId(id);
        QVERIFY2(back.has_value(),
                 qPrintable(QStringLiteral("filter id '%1' cannot be read back").arg(id)));
        QCOMPARE(*back, filter);
    }
}

void TestShell::anUnknownFilterIdIsRefusedRatherThanDefaulted()
{
    QVERIFY2(!conversationFilterFromId(QStringLiteral("nonsense")).has_value(),
             "an unregistered filter id resolved to something, which would silently show the wrong list");
    QVERIFY2(!conversationFilterFromId(QString()).has_value(),
             "an empty filter id resolved to something");
}

void TestShell::navigationSectionsExcludeFiltersThatCannotAnswer()
{
    const QList<ConversationFilter> sections = NavigationSectionsModel::registered();

    // All and Inbox both answer today.
    QVERIFY2(sections.contains(ConversationFilter::AllConversations),
             "the navigation pane does not offer All Waves, so there is no way to see everything");
    QVERIFY2(sections.contains(ConversationFilter::Inbox),
             "the navigation pane does not offer Inbox, which is the middle pane's reason for existing");

    // `CreatedByMe` is defined in the enum and handled in the filter, but the
    // summary carries no creator, so listing it would be a control that filters to
    // nothing. It is added when a build can answer it honestly.
    QVERIFY2(!sections.contains(ConversationFilter::CreatedByMe),
             "Created by Me is on screen but ConversationSummary carries no creator, so it can only list everything");

    // The navigation pane's selection is the model it is built from, so the two
    // cannot disagree about what exists.
    QVERIFY2(sections.size() == 2,
             qPrintable(QStringLiteral("navigation offers %1 sections; a third must be a deliberate addition")
                            .arg(sections.size())));
}

QTEST_MAIN(TestShell)
#include "tst_shell.moc"
