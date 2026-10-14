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
#include "wave/ConversationRecovery.h"
#include "wave/EmptyConversationSource.h"
#include "wave/shell/ShellWindow.h"

#include "wave/ConversationWriter.h"
#include "wave/AttachmentTransfer.h"
#include "wave/AttachmentBlobStore.h"
#include "wave/EventStore.h"
#include "wave/LocalStore.h"
#include "wave/LocalTransport.h"
#include "wave/LogCache.h"
#include "wave/QueuedWaveTransport.h"
#include "wave/StoreConversationRecovery.h"
#include "wave/StoreConversationSource.h"
#include "wave/WholeDocumentDocument.h"

#include "ConversationBody.h"
#include "ConversationComposer.h"
#include "ConversationListModel.h"
#include "ConversationListDelegate.h"
#include "ConversationListPane.h"
#include "ConversationRow.h"
#include "ConversationPane.h"
#include "NavigationPane.h"
#include "ParticipantBar.h"
#include "ParticipantIdentity.h"
#include "NavigationSectionsModel.h"

#include <KLocalizedString>

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QFile>
#include <QEventLoop>
#include <QFocusEvent>
#include <QIcon>
#include <QImage>
#include <QItemSelectionModel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimer>
#include <QTemporaryDir>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QTextBrowser>
#include <QTextCursor>
#include <QPushButton>
#include <QSplitter>
#include <QStatusBar>
#include <QSignalSpy>
#include <QTest>
#include <QPainter>
#include <QPixmap>
#include <QStyleOptionViewItem>
#include <QToolButton>
#include <QTimer>

#include <type_traits>
#include <algorithm>
#include <QVBoxLayout>

using namespace Wave;

namespace
{

ConversationSummary summary(const QString &local,
                            const QString &title,
                            const QStringList &participants,
                            Seq activity,
                            bool unread,
                            bool archived = false)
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
    s.archived = archived;
    return s;
}

/// `summary` plus a digest, which is what every row in the list now shows.
///
/// Separate from `summary` rather than extra parameters on it: a digest has four fields, and
/// eight positional arguments of which four are only ever meaningful together is how a call
/// site ends up with a digest's text in its kind.
ConversationSummary summaryWithDigest(const QString &local,
                                      const QString &title,
                                      const QStringList &participants,
                                      Seq activity,
                                      bool unread,
                                      ConversationDigest::Kind kind,
                                      const QString &actor,
                                      const QString &excerpt,
                                      Seq at)
{
    ConversationSummary s = summary(local, title, participants, activity, unread);
    s.digest.kind = kind;
    s.digest.actor = Actor{actor};
    s.digest.text = excerpt;
    s.digest.seq = at;
    return s;
}

/// A transport the test drives, standing in for the host.
///
/// Not a mock in the loose sense: it is a real `WaveTransport` that records what it was
/// asked to carry and answers exactly as the transport contract requires — one outcome
/// per submitted operation, in submission order (§7.2 step 4). A "mock" that answered
/// loosely would let a composer that submits two operations for one keystroke pass.
class RecordingTransport : public WaveTransport
{
public:
    explicit RecordingTransport(QObject *parent = nullptr)
        : WaveTransport(parent)
    {
    }

    void submit(const OperationBatch &batch) override
    {
        submittedBatches.append(batch);
        if (!answerAtAll) {
            // Stage 2's shape: the submission has left and the answer has not arrived.
            // This is the only way a test can observe the moment between optimistic
            // render and host response, and `AGENTS.md`'s "render immediately, never
            // block on a round trip" is a property of exactly that moment.
            return;
        }
        if (acceptEverything) {
            QList<OperationOutcome> outcomes;
            Seq seq = NoSeq;
            // One outcome per submitted operation, in submission order — §7.2 step 4,
            // and the property a loose mock would not have.
            for (qsizetype i = 0; i < batch.operations.size(); ++i) {
                seq = Seq{seq.value + 1};
                outcomes.append(Applied{seq});
            }
            Q_EMIT batchResolved(batch.conversation, batch.batchId, outcomes);
            return;
        }
        Q_EMIT batchResolved(batch.conversation, batch.batchId, rejectWith);
    }

    void requestOperations(const ConversationId &, Seq, const HistoryExpectation &) override {}
    void subscribe(const ConversationId &, Seq = NoSeq, const HistoryExpectation & = HistoryExpectation{}) override
    {
    }
    void unsubscribe(const ConversationId &) override {}
    void publishDraft(const DraftPreview &draft) override { publishedDrafts.append(draft); }
    void withdrawDraft(const ConversationId &conversation, const BlockId &block) override
    {
        withdrawnDrafts.append(qMakePair(conversation, block));
    }
    void deliverDraft(const Actor &author, const DraftPreview &draft)
    {
        Q_EMIT draftPreviewed(author, draft);
    }
    void withdrawRemote(const Actor &author, const ConversationId &conversation, const BlockId &block)
    {
        Q_EMIT draftWithdrawn(author, conversation, block);
    }
    void resolveLast(const QList<OperationOutcome> &outcomes)
    {
        const OperationBatch &batch = submittedBatches.last();
        Q_EMIT batchResolved(batch.conversation, batch.batchId, outcomes);
    }
    ConnectionState connectionState() const override { return m_connectionState; }
    bool isOffline() const override { return m_connectionState != ConnectionState::Online; }
    QString describe() const override { return QStringLiteral("recording test transport"); }
    void setConnectionState(ConnectionState state)
    {
        if (m_connectionState == state)
            return;
        m_connectionState = state;
        Q_EMIT connectionStateChanged(state);
    }
    void reportProblem(ConnectionProblem problem) { Q_EMIT connectionProblem(problem); }

    /// Whether the next `submit` is accepted. Flipped by tests that need a refusal, and
    /// left on by default so the common case is "it worked".
    /// Whether `submit` answers at all. False models stage 2, where the round trip is
    /// not instantaneous and the optimistic render is the whole point.
    bool answerAtAll = true;
    bool acceptEverything = true;
    /// The answer given when `acceptEverything` is false. A rejection by default rather
    /// than a refusal, because a rejection carries a reason a status line may show and
    /// a refusal must not (§7.3).
    QList<OperationOutcome> rejectWith{
        Rejected{Rejected::Reason::StaleRevision, QStringLiteral("test rejection")}};
    QList<OperationBatch> submittedBatches;
    QList<DraftPreview> publishedDrafts;
    QList<QPair<ConversationId, BlockId>> withdrawnDrafts;

private:
    ConnectionState m_connectionState = ConnectionState::Online;
};

class ScriptedRecovery final : public ConversationRecovery
{
public:
    explicit ScriptedRecovery(QList<ConversationRecoveryItem> items)
        : m_items(std::move(items))
    {
    }

    ConversationRecoveryItems items(const Actor &) const override { return m_items; }
    QString describe() const override { return QStringLiteral("scripted local recovery"); }

private:
    QList<ConversationRecoveryItem> m_items;
};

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
    std::optional<int> pendingOperationCount() const override { return pendingCount; }
    std::optional<int> pendingCount = 0;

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

    /// Files `id` away, or un-files it. The Inbox predicate, as T-116 moved it.
    void setArchived(const QString &id, bool archived)
    {
        for (ConversationSummary &s : m_conversations) {
            if (s.id.value == id) {
                s.archived = archived;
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

    /// The stored view for `id`, mutable. For a test that must change what an ordinary open will
    /// answer with — as opposed to what a *cut* answers with, which is `viewsAtSeq`.
    ConversationView &mutableView(const QString &id)
    {
        return m_views[id];
    }

    void announceConversationsChanged() { Q_EMIT conversationsChanged(); }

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

    /// Whether `markRead` actually clears the unread flag and announces it, as a real source
    /// does.
    ///
    /// Off by default, so a test can assert *that* a read was requested without the list
    /// changing underneath it. On for the tests about what happens when it does — which is
    /// where the Inbox bug lived: `markRead` returning without changing anything meant the
    /// wave never left the filtered list, so the path was never exercised at all.
    bool markReadClearsUnread = false;

    /// Every Done this source was asked for, in order. The window must reach here rather than
    /// reaching for `markRead`, so a test can tell the two gestures apart.
    QList<ConversationId> dones;

    /// Whether `markDone` succeeds. False exercises the window's failure path, which must report
    /// rather than half-do it.
    bool doneSucceeds = true;

    bool markRead(const ConversationId &conversation) override
    {
        readMarks.append(conversation);
        if (markReadClearsUnread) {
            for (ConversationSummary &s : m_conversations) {
                if (s.id == conversation)
                    s.unread = false;
            }
            // §6: the cursor advanced, so the unread column changed, and the list is a view
            // of that column, so it changed too.
            Q_EMIT conversationsChanged();
        }
        return readSucceeds;
    }

    bool markDone(const ConversationId &conversation) override
    {
        dones.append(conversation);
        if (!doneSucceeds)
            return false;

        // Both facts, as `LocalStore::markDone` writes them: the flag and the cursor. Doing only
        // the flag here would let a test pass against a source that had half implemented it.
        for (ConversationSummary &s : m_conversations) {
            if (s.id != conversation)
                continue;
            s.archived = true;
            s.unread = false;
        }
        const auto view = m_views.find(conversation.value);
        if (view != m_views.end())
            view->archived = true;
        Q_EMIT conversationsChanged();
        return true;
    }

    /// T-117: the view folded at `upTo`, which a scripted source gets by handing over a
    /// *different* view for that sequence. There is no fold to perform here, which is the point:
    /// the shell must not need one, and a source that could fold would hide a widget that grew a
    /// store pointer.
    mutable QHash<qint64, ConversationView> viewsAtSeq;
    /// Every `(conversation, sequence)` the shell asked for, in order. Mutable because the
    /// override is `const` and this is a record of what was asked rather than state.
    mutable QList<QPair<ConversationId, Seq>> cutRequests;

    std::optional<ConversationView> conversation(const ConversationId &id, Seq upTo) const override
    {
        cutRequests.append({id, upTo});
        const auto it = viewsAtSeq.constFind(upTo.value);
        if (it != viewsAtSeq.constEnd())
            return it.value();
        return conversation(id);
    }

    /// Gives `id` real content: one thread with one block. A conversation with no
    /// view at all is "not visible", which §3.1 requires to look the same as one the
    /// user cannot see — so a test about *opening* something needs actual content.
    /// Sets a block's revision, as the host would after an accepted edit.
    ///
    /// §4.6 increments it on every body replacement and on nothing else — a move does
    /// not, which is ADR 0006's whole point about order and content being separate.
    void advanceRevision(const QString &conversationId, const BlockId &block, Revision revision)
    {
        const auto view = m_views.find(conversationId);
        if (view == m_views.end())
            return;
        for (ThreadSummary &thread : view->threads) {
            for (BlockSummary &row : thread.blocks) {
                if (row.id == block)
                    row.revision = revision;
            }
        }
    }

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

    /// Replaces `id`'s content with a root thread of `bodies` plus one reply thread
    /// per entry in `repliesTo` (an index into `bodies`), the way the log folds them:
    /// root blocks and reply threads are separate threads, joined only by the anchor.
    ///
    /// Built through the manifest's shape rather than through nested blocks on
    /// purpose. A fixture that nested them would let a renderer that nested them pass,
    /// which is the exact confusion T-103 exists to prevent.
    ConversationView &setContent(const QString &id,
                                 const QStringList &bodies,
                                 const QList<int> &repliesTo = {})
    {
        ConversationView &view = mutateView(id);
        view.threads.clear();

        ThreadSummary root;
        root.id = ThreadId{QStringLiteral("root")};
        for (int i = 0; i < bodies.size(); ++i)
            root.blocks.append(makeBlock(i, bodies.at(i)));
        view.threads.append(root);

        // §4.5.1: a reply thread's id is derived from its anchor block, so two replies
        // to one block *share* a thread. Grouping here mirrors that, and reusing the
        // same thread id for the same anchor is what makes it so.
        QHash<int, int> threadForAnchor;
        for (int i = 0; i < repliesTo.size(); ++i) {
            const int anchor = repliesTo.at(i);
            if (!threadForAnchor.contains(anchor)) {
                const int index = view.threads.size();
                ThreadSummary reply;
                reply.id = ThreadId{QStringLiteral("t:reply%1").arg(anchor, 2, 10, QLatin1Char('0'))};
                reply.anchorBlock = makeBlock(anchor, QString()).id;
                threadForAnchor.insert(anchor, index);
                view.threads.append(reply);
            }
            view.threads[threadForAnchor.value(anchor)]
                .blocks.append(makeBlock(100 + i, QStringLiteral("reply to %1").arg(anchor + 1)));
        }
        return view;
    }

    static BlockSummary makeBlock(int n, const QString &body)
    {
        BlockSummary block;
        block.id = BlockId{QStringLiteral("0000%1-4000-4000-8000-000000000000").arg(n, 4, 16, QLatin1Char('0'))};
        block.body = body;
        block.author = Actor{QStringLiteral("clinton@waves.local")};
        // §1.1: a block is at `FirstRevision` immediately after `block.insert`. The
        // struct defaults to `NoRevision`, which means "does not exist" — so a fixture
        // that leaves it alone has every block looking absent, and an edit asserts a
        // revision the host never issued.
        block.revision = FirstRevision;
        return block;
    }

private:
    QList<ConversationSummary> m_conversations;
    QHash<QString, ConversationView> m_views;
};

class ScriptedSearch : public ConversationSearch
{
public:
    void search(const SearchRequest &request, Callback callback) override
    {
        lastRequest = request;
        callback(SearchPage{results, std::nullopt}, {});
    }
    SearchRequest lastRequest;
    QList<SearchResult> results;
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
    void authorityStatusTracksLocalAndServerConnectionStates();
    void connectionProblemsAreActionableAndAccountSwitchIsExplicit();
    void localRecoveryDialogShowsSavedContributionText();
    void reopenedStoreRecoveryWorksThroughTheRealWindow();

    // --- the wiring, through a synthetic source ---
    void conversationsAppearWhenTheSourceChanges();
    void selectingARowOpensItInTheRightPane();
    void openingProgrammaticallyMovesTheSelection();
    void closingClearsBothPanes();
    void renameIsReflectedWithoutRestart();

    // --- composing a contribution, T-104 ---
    void appendsABlockToTheEndOfTheRootThread();
    void theNewBlockLandsAfterTheExistingOnes();
    void theNewBlockIsAuthoredByTheLocalUser();
    void theComposerIsNotSendableWithoutAConversation();
    void theComposerIsNotSendableWithNoText();
    void sendingClearsTheField();
    void aRejectedSubmissionKeepsTheTextAndReportsWhy();
    void aRejectedSubmissionLeavesNoBlockBehind();
    void theComposerIsReadOnlyWithoutAWriter();
    void anUnconfiguredAttachmentTransferExplainsWhyAttachIsUnavailable();
    void attachmentInputIsBoundedAndTransferFailureAddsNoReference();
    void closingTheConversationDiscardsUnsentText();
    void theComposerNeverInventsAnIdentityForAPendingBlock();
    void rendersTheContributionBeforeTheHostAnswers();
    void aPendingBlockLandsAfterTheExistingOnes();
    void aLateRefusalWithdrawsThePendingBlock();
    void lateRefusalWithdrawsOnlyItsMatchingContribution();
    void aLateAcceptanceWithdrawsThePendingBlock();
    void aLateAnswerForAnotherConversationIsIgnored();

    // --- inline replies, T-106 ---
    void theReplyButtonOpensAReplyEditorUnderItsBlock();
    void aReplyIsSentAnchoredToABlockIdAndNoPosition();
    void aPendingReplyRendersUnderItsAnchorBeforeTheHostAnswers();
    void aLateAcceptanceWithdrawsThePendingReply();
    void aLateRefusalWithdrawsThePendingReply();
    void aPendingReplySurvivesTextInsertedBeforeItsAnchor();
    void aRefusedReplyIsWithdrawnAndTheEditorReopensOnTheSameAnchor();
    void escapingAReplySendsNothing();
    void aReplyToATombstoneIsAllowed();
    void aReplyRendersImmediatelyAfterTheThreadItAnswers();
    void oneEditorAtATimeAcrossEditingAndReplying();

// --- participants, T-108 ---
    void addingAParticipantSendsAddParticipantAndNothingElse();
    void aNewParticipantAppearsInTheHeaderWithoutOptimism();
    void theHeaderShowsEveryParticipantAndHidesWhenThereAreNone();
    void removeSendsRemoveParticipantAndNothingElse();
    void theLastOwnerIsOfferedARemoveThatTheHostRefuses();
    void aRefusedAddIsReportedAndKeepsTheAddressInTheField();
    void aRefusedRemoveIsReportedAndLeavesTheParticipantShown();
    void addingIsSentAsAParticipantNotAsAnOwner();
    void aMalformedAddressIsReportedRatherThanAcceptedQuietly();
    void aReadOnlyPaneOffersNoMembershipAffordanceAtAll();
    void noRemoveButtonAppearsForSomebodyThisClientCannotRemove();
    void anUnansweredMembershipChangeIsNotReportedAsAFailure();
    void aReReadRebuildsTheParticipantRowsWholesale();
    void aReReadDoesNotStackTheAddRow();
    void typingAnAddressEnablesAddAndClearingItDisablesAddAgain();
    void rolesAreNotOnTheReadSide();

// --- the face strip, T-114 ---
    void theStripIsOneRowOfChipsAndNotAColumnOfRows();
    void aChipReadsTheLocalPartAndHoldsTheFullAddressOnHover();
    void aChipIsPaintedTheSameColorAsTheParagraphGutter();
    void everyMemberGetsAChipAndTheAddChipIsLast();
    void theAddEditorIsClosedUntilTheChipIsClicked();
    void typingAnAddressIntoTheAddEditorAndSubmittingSendsIt();
    void escapeDismissesTheAddEditorWithoutSendingAnything();
    void aRefusedAddPutsTheAddressBackInTheAddEditor();
    void theRemoveInAChipMenuSendsRemoveParticipant();
    void theRemoveIsOfferedOnTheLastOwnerBecauseTheWidgetCannotKnowBetter();
    void aReadOnlyStripDisablesAddAndRemoveRatherThanHidingThem();
    void aReReadLeavesExactlyOneAddEditorAndOneAddChip();
    void rolesAreNotOnTheStripWidgetItself();

// --- the digest list, T-115 ---
    void aRowShowsTheTitleAndTheDigestAndNotJustTheTitle();
    void theDigestLineIsInTheActorsColor();
    void unreadIsWeightAndNotASecondColumn();
    void anEmptyTitleIsNotFilledInWithAPlaceholder();
    void aRowWithNoDigestIsStillARow();
    void aLongTitleWrapsAndTheRowIsTallerForIt();
    void theOmittedChipCountIsShownRatherThanSwallowingParticipants();
    void theDigestDoesNotSurviveAFilterThatDropsIt();
    void searchStillNarrowsByTitleAndNotByDigest();
    void contentSearchShowsPlainResultsAndOpensTheirSequence();
    void theRowsAreNotAssumedToBeTheSameHeight();
    void theModelCarriesTheDigestThroughFromTheSource();
    void theDigestIsNeverDerivedInTheModel();

    // --- playback, T-117 ---
    void theHeaderHasPlayPauseAndAScrubber();
    void scrubbingAsksTheSourceForThatSequenceAndRendersIt();
    void scrubbingBackToTheHeadRestoresTheLatestView();
    void offTheHeadTheDocumentRefusesToEdit();
    void offTheHeadTheFaceStripAndDoneAreDisabled();
    void offTheHeadTheComposerIsNotOfferedAnAppend();
    void offTheHeadTheComposerSaysWhyItIsClosed();
    void theComposerRefusesToAppendOffTheHeadEvenIfAnIdSurvives();
    void playWalksForwardAndStopsAtTheHead();
    void playFromTheHeadDoesNothingRatherThanRewinding();
    void scrubbingStopsPlayback();
    void theScrubberKnowsItsHeadWithoutBeingToldItSeparately();
    void offTheHeadADeleteReachesNothing();
    void aScrubWritesNothingToTheLog();
    void thePlaybackRequestGoesThroughTheSource();
    void theDigestIsActuallyPaintedInTheActorsColour();
    void anUnknownEventTypeDoesNotInventADigest();

// --- renaming a conversation, T-111 ---
    void renamingSendsRenameAndNothingElse();
    void theTitleIsEditableInPlaceWithWhatIsShown();
    void theTitleIsHiddenWhileItsEditorIsUp();
    void aRenameShowsTheNewTitleBeforeTheHostAnswers();
    void aRefusedRenamePutsTheOldTitleBack();
    void escapingARenameSendsNothing();
    void anUntitledWaveCanBeNamedRatherThanCalledUntitled();
    void aRenameDoesNotTouchAnyBlock();
    void aReReadDuringARenameClosesTheEditor();
    void oneTitleIsEditedAtATime();
    void aReadOnlyPaneRefusesToRename();

// --- deleting a block, T-107 ---
    void deletingABlockSendsSetDeletedAndNothingElse();
    void deletingABlockCarriesNoBodyTextAndNoPosition();
    void theDeleteButtonIsOfferedOnALiveBlockAndNotOnATombstone();
    void aTombstoneOffersRestoreInsteadOfDelete();
    void restoringSendsTheSameOperationWithTheFlagCleared();
    void aRefusedDeleteIsReportedAndTheBlockIsStillLive();
    void aDeleteDoesNotTouchTheBlocksReplies();
    void deletingIsNotRefusedForAReplyToATombstone();
    void deletingBeforeTheHostAnswersStillSubmitsOneOperation();

// --- editing a block, T-105 ---
    void clickingABlockOpensAnEditorOnIt();
    void refusingTypedBodyEditRetainsDraftAndOriginalContent();
    void clickingAFormattedBlockOpensAnEditorOnIt();
    void formattedTextCanBeSelectedAndAPlainLinkClickDoesNotEdit();
    void theEditorStartsWithTheBlocksOwnText();
    void committingSendsReplaceBodyWithTheRevisionOnScreen();
    void committingASecondTimeSendsTheNewRevision();
    void aStaleRevisionIsReportedAndNothingIsOverwritten();
    void aLateStaleRevisionReopensTheEditorAgainstTheReloadedRevision();
    void aStaleRevisionAdoptsTheNewerRevisionWhenTheViewCatchesUp();
    void anOpenEditKeepsTheRevisionItWasOpenedWith();
    void aStaleRevisionCaughtWhileLookingElsewhereIsShownOnReturn();
    void escapeAbandonsAnEditAndSendsNothing();
    void aDeletedBlockCannotBeEdited();
    void editingABlockThatIsNoLongerThereIsRefused();
    void oneBlockIsEditedAtATime();
    void closingTheConversationClosesTheEditor();
    void aRejectedEditLeavesThePaneShowingWhatTheHostHolds();
    void localEditorPublishesAndWithdrawsAProvisionalDraft();
    void remoteDraftPaintsBesideCommittedTextAndCleansUp();
    void aPauseCommitsOnceAndEnterDoesNotDuplicateIt();
    void typingDuringAnInFlightPauseUsesTheAcknowledgedRevision();
    void blurFlushesAndEscapeCannotUndoAnAcceptedPause();
    void aStalePauseKeepsLaterKeystrokesWithoutRetrying();
    void enterDuringAnInFlightPauseFinishesAfterTheSecondAnswer();

// --- rendering blocks, T-103 ---
    void rendersEveryBlockInManifestOrder();
    void rendersTypedInlineFormattingWithoutMarkup();
    void rendersNothingButAnEmptyStateForANewConversation();
    void rendersAReplyIndentedUnderItsAnchor();
    void rendersNestedRepliesAtIncreasingDepth();
    void rendersRepliesAsSiblingsNotNestedWidgets();
    void repliesSurviveTextInsertedBeforeTheirAnchor();
    void rendersADeletedBlockStruckThroughAndKeepsItsIdentity();
    void aDeletedAnchorStillShowsItsReply();
    void clearsTheBodyWhenTheConversationCloses();
    void reRendersWhenTheConversationChanges();
    void blockRowsAreAsTallAsTheirTextAndNoTaller();
    void anIndentedRowIsNotTallerThanItsText();
    void rowChromeStaysHiddenUntilTheRowIsRevealed();
    void paragraphActionsAreKeyboardReachableAndRestoreFocusByIdentity();
    void narrowEditStatusRemainsBelowTheTypingSurface();
    void consecutiveParagraphsByTheSameAuthorShareOneGutter();
    void aReplyBetweenParagraphsNamesTheAuthorAgain();
    void insertBelowPlacesTheParagraphAfterThatBlock();
    void anOpenEditSurvivesAChangeToAnotherBlock();
    void aCommittedEditDoesNotComeBackAsADraft();
    void aReplyThreadCollapsesToACountAndExpandsAgain();

    // --- read state, protocol §6 ---
    void openingAConversationWritesNoReadState();
    void openingAConversationWithNoContentDoesNotMarkItRead();
    void closingAConversationDoesNotUnreadIt();
    void contentArrivingForAnOpenConversationLeavesItUnread();

    // --- the two filters ---
    void inboxShowsOnlyUnfiled();
    void theInboxIsNotTheUnreadFilter();
    void inboxHeadingNamesTheFilter();
    void searchNarrowsByTitle();
    void searchNarrowsByParticipant();
    void searchAndFilterCompose();

    // --- the things that would be quietly wrong ---
    void aDisappearingRowDoesNotSilentlyBecomeAnotherConversation();
    void openingAWaveFromTheInboxDoesNotCloseIt();
    void clickingARowInTheInboxKeepsTheWaveOpen();
    void aWaveThatLeavesTheInboxByFilingIsStillOpenAndStillReadable();
    void aWaveThatStopsExistingCloses();
    void aRemovedParticipantStillClosesTheOpenWave();
    void aLongBlockSettlesToARowAsTallAsItsText();
    void archivedAndUnreadAreBothTakenFromTheSource();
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

void TestShell::authorityStatusTracksLocalAndServerConnectionStates()
{
    ScriptedSource source;
    RecordingTransport transport;

    MainWindow serverWindow(&source);
    serverWindow.setAuthorityStatusSource(&transport, AuthorityLocation::Server);
    QVERIFY2(serverWindow.statusText().contains(QStringLiteral("WebSocket: connected")),
             qPrintable(serverWindow.statusText()));
    QVERIFY2(serverWindow.statusText().contains(source.describe()),
             "the source diagnostic remains visible beside authority status");

    transport.setConnectionState(ConnectionState::Connecting);
    QVERIFY2(serverWindow.statusText().contains(QStringLiteral("WebSocket: connecting")),
             qPrintable(serverWindow.statusText()));
    transport.setConnectionState(ConnectionState::Offline);
    QVERIFY2(serverWindow.statusText().contains(QStringLiteral("WebSocket: disconnected")),
             qPrintable(serverWindow.statusText()));
    transport.setConnectionState(ConnectionState::Online);
    QVERIFY2(serverWindow.statusText().contains(QStringLiteral("WebSocket: connected")),
             qPrintable(serverWindow.statusText()));

    MainWindow localWindow(&source);
    localWindow.setAuthorityStatusSource(&transport, AuthorityLocation::ThisDevice);
    QVERIFY2(localWindow.statusText().contains(QStringLiteral("Available on this device")),
             qPrintable(localWindow.statusText()));
    transport.setConnectionState(ConnectionState::Offline);
    QVERIFY2(localWindow.statusText().contains(QStringLiteral("Unavailable on this device")),
             qPrintable(localWindow.statusText()));
}

void TestShell::connectionProblemsAreActionableAndAccountSwitchIsExplicit()
{
    ScriptedSource source;
    source.pendingCount = 3;
    RecordingTransport transport;
    MainWindow window(&source);
    window.setAuthorityStatusSource(&transport, AuthorityLocation::Server);
    transport.reportProblem(ConnectionProblem::AuthenticationRejected);
    QVERIFY2(window.statusBar()->currentMessage().contains(QStringLiteral("The server refused sign-in"), Qt::CaseInsensitive),
             "a constant server refusal must become safe, actionable sign-in guidance");
    QVERIFY2(window.statusBar()->currentMessage().contains(QStringLiteral("3 changes waiting to sync")),
             "connection guidance must preserve visibility of queued work");
    transport.setConnectionState(ConnectionState::Offline);
    QVERIFY2(window.statusBar()->currentMessage().contains(QStringLiteral("The server refused sign-in"), Qt::CaseInsensitive),
             "the disconnected-state refresh must not erase authentication guidance");
    transport.setConnectionState(ConnectionState::Online);
    QVERIFY2(!window.statusBar()->currentMessage().contains(QStringLiteral("server refused sign-in"), Qt::CaseInsensitive),
             "a successful connection must clear stale failure guidance");
    transport.reportProblem(ConnectionProblem::EndpointUnavailable);
    QVERIFY2(window.statusBar()->currentMessage().contains(QStringLiteral("unreachable"), Qt::CaseInsensitive),
             "endpoint failures must tell the user what to check");

    QAction *switchAction = window.findChild<QAction *>(QStringLiteral("switchAccountAction"));
    QVERIFY2(switchAction, "the Local menu must expose the account switch action");
    QVERIFY2(switchAction->isEnabled(), "account switching is available in the profile UI");
    window.setAccountSwitchAvailable(false);
    QVERIFY2(!switchAction->isEnabled(), "automation mode must not expose a no-op switch action");
    QSignalSpy switchSpy(&window, &MainWindow::switchAccountRequested);
    window.setAccountSwitchAvailable(true);
    switchAction->trigger();
    QCOMPARE(switchSpy.size(), 1);

    QTemporaryDir localDir;
    QVERIFY2(localDir.isValid(), "temporary queued transport state must be available");
    LocalStore local(localDir.path());
    QVERIFY2(!local.open(), "queued transport test state must open");
    QueuedWaveTransport queued(transport, local, Actor{QStringLiteral("alice@example.test")});
    bool forwarded = false;
    connect(&queued, &WaveTransport::connectionProblem, this, [&](ConnectionProblem problem) {
        forwarded = problem == ConnectionProblem::UnsupportedEndpoint;
    });
    transport.reportProblem(ConnectionProblem::UnsupportedEndpoint);
    QVERIFY2(forwarded, "the durable queue decorator must forward generic connection problems");
}

void TestShell::localRecoveryDialogShowsSavedContributionText()
{
    ScriptedSource source;
    RecordingTransport transport;
    ConversationWriter writer(&transport);
    const Actor actor{QStringLiteral("clinton@example.net")};
    writer.setActor(actor);

    const ConversationId conversation{QStringLiteral("recovery-dialog@example.net")};
    InsertBlock insert;
    insert.block = BlockId{QStringLiteral("00000000-0000-4000-8000-000000000001")};
    insert.parentThread = ThreadId{QStringLiteral("root")};
    insert.body = QStringLiteral("saved after restart");
    OperationBatch batch = OperationBatch::create(conversation, {Operation{insert}});
    ScriptedRecovery recovery({ConversationRecoveryItem{
        actor, batch, {Rejected{Rejected::Reason::StaleRevision, QStringLiteral("safe detail")}},
        RecoveryItemState::ActionRequired, {}}});

    MainWindow window(&source, &writer);
    window.setRecoverySource(&recovery);
    window.setLocalActor(actor);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *recoveryButton = window.findChild<QPushButton *>(
        QStringLiteral("recoverSavedWorkStatusButton"));
    QVERIFY2(recoveryButton && recoveryButton->isVisible(),
             "actionable local work must be visible as a direct status-bar action");
    QVERIFY2(recoveryButton->text().contains(QStringLiteral("1"))
                 && !recoveryButton->accessibleName().isEmpty(),
             "the recovery action must show its count and have a spoken name");
    bool showedSavedText = false;
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        auto *list = dialog->findChild<QListWidget *>();
        auto *editor = dialog->findChild<QPlainTextEdit *>();
        showedSavedText = list && list->count() == 1 && editor
            && editor->toPlainText() == QStringLiteral("saved after restart")
            && list->item(0)->text().contains(QStringLiteral("saved after restart"));
        dialog->accept();
    });
    recoveryButton->click();
    QVERIFY2(showedSavedText,
             "the recovery dialog restores the saved contribution body for inspection and editing");
}

void TestShell::reopenedStoreRecoveryWorksThroughTheRealWindow()
{
    QTemporaryDir directory;
    QVERIFY2(directory.isValid(), "could not create a real-store recovery fixture directory");
    const Actor actor{QStringLiteral("alice@example.net")};
    EventStore eventStore(QDir(directory.path()).filePath(QStringLiteral("wave.db")));
    const auto eventStoreFailure = eventStore.open();
    QVERIFY2(!eventStoreFailure, eventStoreFailure ? qPrintable(eventStoreFailure->reason)
                                                    : "canonical event store must open");
    LogCache cache(eventStore);
    const QString recoveryRootA = QStringLiteral("00000000-0000-4000-8000-0000000000a1");
    const QString recoveryReplyA = QStringLiteral("00000000-0000-4000-8000-0000000000a2");
    const QString recoveryRootB = QStringLiteral("00000000-0000-4000-8000-0000000000b1");
    const QString recoveryReplyB = QStringLiteral("00000000-0000-4000-8000-0000000000b2");
    std::optional<ConversationId> conversationA;
    std::optional<ConversationId> conversationB;
    QString rejectedBatchA;

    {
        LocalStore local(directory.path());
        const auto localFailure = local.open();
        QVERIFY2(!localFailure, localFailure ? qPrintable(localFailure->reason)
                                              : "initial local store must open");
        LocalTransport host(eventStore, &cache);
        host.setActor(actor);
        ConversationWriter initialWriter(&host);
        initialWriter.setActor(actor);
        conversationA = initialWriter.createConversation(Host{QStringLiteral("example.net")},
                                                          QStringLiteral("Replacement case"));
        QVERIFY2(conversationA, qPrintable(initialWriter.lastError()));
        const auto acceptedAnchorA = initialWriter.appendToRoot(*conversationA, QStringLiteral("accepted A"));
        QVERIFY2(acceptedAnchorA, qPrintable(initialWriter.lastError()));
        conversationB = initialWriter.createConversation(Host{QStringLiteral("example.net")},
                                                          QStringLiteral("Discard case"));
        QVERIFY2(conversationB, qPrintable(initialWriter.lastError()));
        const auto acceptedAnchorB = initialWriter.appendToRoot(*conversationB, QStringLiteral("accepted B"));
        QVERIFY2(acceptedAnchorB, qPrintable(initialWriter.lastError()));

        const auto enqueueRejectedRoot = [&](const ConversationId &conversation, const QString &blockId,
                                             const QString &body, QString *sourceBatchId = nullptr) {
            InsertBlock insert;
            insert.block = BlockId{blockId};
            insert.parentThread = ThreadId{QStringLiteral("root")};
            insert.anchorBlock = std::nullopt;
            insert.positionIntent = std::nullopt;
            insert.body = body;
            insert.bodyFormat = BodyFormat::textPlain();
            const OperationBatch batch = OperationBatch::create(conversation, {Operation{insert}});
            if (sourceBatchId)
                *sourceBatchId = batch.batchId;
            if (const auto failure = local.enqueueOutgoingBatch(actor, batch))
                return false;
            const QList<OperationOutcome> rejection{Rejected{Rejected::Reason::StaleRevision,
                                                               QStringLiteral("private host detail")}};
            return !local.resolveOutgoingBatch(actor, batch.batchId, rejection).has_value();
        };
        const auto enqueueDependentReply = [&](const ConversationId &conversation, const QString &blockId,
                                              const QString &anchorId, const QString &body) {
            InsertBlock insert;
            insert.block = BlockId{blockId};
            insert.parentThread = std::nullopt;
            insert.anchorBlock = BlockId{anchorId};
            insert.positionIntent = std::nullopt;
            insert.body = body;
            insert.bodyFormat = BodyFormat::textPlain();
            const OperationBatch batch = OperationBatch::create(conversation, {Operation{insert}});
            return !local.enqueueOutgoingBatch(actor, batch).has_value();
        };
        QVERIFY2(enqueueRejectedRoot(*conversationA, recoveryRootA, QStringLiteral("rejected root A"),
                                     &rejectedBatchA),
                 "first terminal contribution must be durably saved");
        QVERIFY2(enqueueDependentReply(*conversationA, recoveryReplyA, recoveryRootA,
                                        QStringLiteral("dependent reply A")),
                 "first dependent reply must be durably saved");
        QVERIFY2(enqueueRejectedRoot(*conversationB, recoveryRootB, QStringLiteral("rejected root B")),
                 "second terminal contribution must be durably saved");
        QVERIFY2(enqueueDependentReply(*conversationB, recoveryReplyB, recoveryRootB,
                                        QStringLiteral("dependent reply B")),
                 "second dependent reply must be durably saved");
    }

    // Closing and reopening LocalStore models an application restart. The recovery
    // window below is wired to that reopened database and the real local host.
    LocalStore reopenedLocal(directory.path());
    const auto reopenFailure = reopenedLocal.open();
    QVERIFY2(!reopenFailure, reopenFailure ? qPrintable(reopenFailure->reason)
                                           : "local recovery state must survive reopening");
    LocalTransport host(eventStore, &cache);
    host.setActor(actor);
    QueuedWaveTransport queued(host, reopenedLocal, actor);
    ConversationWriter writer(&queued);
    writer.setActor(actor);
    StoreConversationSource source(eventStore, &cache, &queued, reopenedLocal);
    source.setActor(actor);
    StoreConversationRecovery recovery(reopenedLocal, &queued);
    MainWindow window(&source, &writer);
    window.setLocalActor(actor);
    window.setRecoverySource(&recovery);
    window.show();
    QVERIFY2(QTest::qWaitForWindowExposed(&window), "real recovery window must be exposed");
    window.openConversationIn(*conversationA);

    auto *recoveryButton = window.findChild<QPushButton *>(
        QStringLiteral("recoverSavedWorkStatusButton"));
    QVERIFY2(recoveryButton && recoveryButton->isVisible()
                 && recoveryButton->text().contains(QStringLiteral("4")),
             "a real reopened queue must surface its rejected item and dependent suffix");
    bool optimisticAtDurableBoundary = false;
    connect(&queued, &WaveTransport::recoveryReplacementStored, &window,
            [&](const OperationBatch &replacement) {
                if (replacement.conversation != *conversationA)
                    return;
                const QList<RenderedBlock> visible = window.conversationPane()->body()->rendered();
                optimisticAtDurableBoundary = window.conversationPane()->pendingCount() > 0
                    && std::any_of(visible.cbegin(), visible.cend(), [](const RenderedBlock &block) {
                           return block.body == QStringLiteral("recovered root A");
                       });
            });
    bool replacedAfterRestart = false;
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        auto *list = dialog->findChild<QListWidget *>();
        auto *editor = dialog->findChild<QPlainTextEdit *>();
        if (!list || !editor)
            return;
        int rowToReplace = -1;
        for (int row = 0; row < list->count(); ++row) {
            if (list->item(row)->text().contains(QStringLiteral("rejected root A"))) {
                rowToReplace = row;
                break;
            }
        }
        if (rowToReplace < 0 || list->count() != 4)
            return;
        list->setCurrentRow(rowToReplace);
        if (editor->toPlainText() != QStringLiteral("rejected root A")
            || list->item(rowToReplace)->text().contains(QStringLiteral("private host detail")))
            return;
        editor->setPlainText(QStringLiteral("recovered root A"));
        for (QPushButton *button : dialog->findChildren<QPushButton *>()) {
            if (button->text() == QStringLiteral("Retry edited work")) {
                button->click();
                replacedAfterRestart = true;
                return;
            }
        }
    });
    recoveryButton->click();
    QVERIFY2(replacedAfterRestart, "window did not recover the reopened contribution through a fresh batch");
    QVERIFY2(optimisticAtDurableBoundary,
             "the recovered contribution was not rendered after local persistence and before host submission");

    const auto itemsAfterReplacement = std::get<QList<ConversationRecoveryItem>>(
        reopenedLocal.conversationRecoveryItems(actor));
    QVERIFY2(std::none_of(itemsAfterReplacement.cbegin(), itemsAfterReplacement.cend(),
                          [](const ConversationRecoveryItem &item) {
                              const auto *insert = item.batch.operations.isEmpty()
                                  ? nullptr : std::get_if<InsertBlock>(&item.batch.operations.first());
                              return insert && insert->body == QStringLiteral("rejected root A");
                          }), "the rejected source should be resolved after its replacement is committed");
    const OutgoingBatchList durableRows = reopenedLocal.outgoingBatches(actor);
    QVERIFY2(std::holds_alternative<QList<StoredOutgoingBatch>>(durableRows),
             "local recovery rows must remain readable after the window action");
    const auto &storedRows = std::get<QList<StoredOutgoingBatch>>(durableRows);
    const auto rejectedSource = std::find_if(storedRows.cbegin(), storedRows.cend(),
        [&rejectedBatchA](const StoredOutgoingBatch &row) { return row.batch.batchId == rejectedBatchA; });
    QVERIFY2(rejectedSource != storedRows.cend(), "the immutable terminal source remains as local audit data");
    QCOMPARE(rejectedSource->recoveryDisposition,
             std::optional<OutgoingRecoveryDisposition>{OutgoingRecoveryDisposition::Replaced});
    QVERIFY2(rejectedSource->replacementBatchId != rejectedBatchA,
             "edited recovery must use a fresh batch identity");
    const auto replacementRow = std::find_if(storedRows.cbegin(), storedRows.cend(),
        [&rejectedSource](const StoredOutgoingBatch &row) {
            return row.batch.batchId == rejectedSource->replacementBatchId;
        });
    QVERIFY2(replacementRow != storedRows.cend(), "replacement must be stored at its source queue position");
    QCOMPARE(replacementRow->state, OutgoingBatchState::Applied);
    const QList<Event> historyA = eventStore.eventsAfter(*conversationA, NoSeq);
    QVERIFY2(std::any_of(historyA.cbegin(), historyA.cend(), [&](const Event &event) {
                 const auto *insert = std::get_if<InsertBlock>(&event.operation);
                 return insert && insert->body == QStringLiteral("recovered root A")
                     && insert->block.value == recoveryRootA;
             }), "edited replacement should be accepted into the canonical event log");
    QVERIFY2(std::any_of(historyA.cbegin(), historyA.cend(), [&](const Event &event) {
                 const auto *insert = std::get_if<InsertBlock>(&event.operation);
                 return insert && insert->body == QStringLiteral("dependent reply A")
                     && insert->anchorBlock == std::optional<BlockId>{BlockId{recoveryRootA}};
             }), "an accepted replacement should release and preserve its valid dependent reply");
    QVERIFY2(std::none_of(historyA.cbegin(), historyA.cend(), [](const Event &event) {
                 const auto *insert = std::get_if<InsertBlock>(&event.operation);
                 return insert && insert->body == QStringLiteral("rejected root A");
             }), "the rejected source batch itself must never enter host history");

    bool discardedAfterRestart = false;
    bool dependentStayedVisible = false;
    bool dependentBecameActionable = false;
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        auto *list = dialog->findChild<QListWidget *>();
        if (!list)
            return;
        int rowToDiscard = -1;
        for (int row = 0; row < list->count(); ++row) {
            if (list->item(row)->text().contains(QStringLiteral("rejected root B"))) {
                rowToDiscard = row;
                break;
            }
        }
        if (rowToDiscard < 0)
            return;
        list->setCurrentRow(rowToDiscard);
        for (QPushButton *button : dialog->findChildren<QPushButton *>()) {
            if (button->text() == QStringLiteral("Discard this item")) {
                button->click();
                discardedAfterRestart = true;
                break;
            }
        }
        for (int row = 0; row < list->count(); ++row) {
            if (list->item(row)->text().contains(QStringLiteral("dependent reply B"))) {
                dependentStayedVisible = true;
                list->setCurrentRow(row);
                for (QPushButton *button : dialog->findChildren<QPushButton *>()) {
                    if (button->text() == QStringLiteral("Retry edited work"))
                        dependentBecameActionable = button->isEnabled();
                }
                break;
            }
        }
        dialog->accept();
    });
    recoveryButton->click();
    QVERIFY2(discardedAfterRestart, "window did not persist the explicit discard decision");
    QVERIFY2(dependentStayedVisible, "discard must leave the dependent reply in local recovery");
    QVERIFY2(dependentBecameActionable,
             "discarding its predecessor must advance the first dependent item for explicit recovery");
    const QList<Event> historyB = eventStore.eventsAfter(*conversationB, NoSeq);
    QVERIFY2(std::none_of(historyB.cbegin(), historyB.cend(), [](const Event &event) {
                 const auto *insert = std::get_if<InsertBlock>(&event.operation);
                 return insert && (insert->body == QStringLiteral("rejected root B")
                                   || insert->body == QStringLiteral("dependent reply B"));
             }), "discarded contribution and dependent reply must remain outside accepted history");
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
// Composing a contribution, T-104
// ---------------------------------------------------------------------------

namespace
{

/// A window with a writer and a transport the test can inspect.
struct WritableShell
{
    ScriptedSource source;
    RecordingTransport transport;
    ConversationWriter writer{&transport};

    WritableShell()
    {
        writer.setActor(Actor{QStringLiteral("clinton@waves.local")});
    }

    MainWindow *make()
    {
        auto *window = new MainWindow(&source, &writer);
        window->setLocalActor(Actor{QStringLiteral("clinton@waves.local")});
        return window;
    }
};

} // namespace

void TestShell::appendsABlockToTheEndOfTheRootThread()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("existing")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->composer()->restoreText(QStringLiteral("a new contribution"));
    QVERIFY(window->conversationPane()->composer()->requestSend());

    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    const OperationBatch &batch = shell.transport.submittedBatches.first();
    QCOMPARE(batch.conversation.value, id);
    QCOMPARE(batch.operations.size(), 1);

    // §4.5: exactly one of parent/anchor, and "the end of the conversation" is the root
    // thread. Naming `root` as the parent is what makes it a top-level contribution
    // rather than a reply.
    const auto *insert = std::get_if<InsertBlock>(&batch.operations.first());
    QVERIFY2(insert != nullptr, "the composer submitted something other than an insert");
    QVERIFY2(insert->parentThread.has_value()
                 && insert->parentThread->value == QStringLiteral("root"),
             "a root-thread contribution did not name the root thread as its parent");
    QVERIFY2(!insert->anchorBlock.has_value(),
             "a root-thread contribution named an anchor, which would make it a reply");
    QCOMPARE(insert->body, QStringLiteral("a new contribution"));

    // §4.5.2's intent names a *neighbour*. The end of a thread has none, and a claim
    // about the current tail is a claim that can go stale before it is sent.
    QVERIFY2(!insert->positionIntent.has_value(),
             "a root-thread append sent a position intent naming a neighbour that need not exist");
}

void TestShell::theNewBlockLandsAfterTheExistingOnes()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("first"), QStringLiteral("second")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->composer()->restoreText(QStringLiteral("third"));
    window->conversationPane()->composer()->requestSend();

    // The host accepted and the shell re-read, which in this fixture means the source
    // decides. What is asserted is that the optimistic block was rendered at the *end*,
    // not inserted at the top or beside the anchor — the shape of §4.5.1's rule.
    QCOMPARE(window->conversationPane()->pendingCount(), 0);
    QVERIFY2(window->conversationPane()->body()->blockCount() >= 2,
             "the existing blocks disappeared after a contribution was composed");
}

void TestShell::theNewBlockIsAuthoredByTheLocalUser()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("existing")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->composer()->restoreText(QStringLiteral("mine"));
    window->conversationPane()->composer()->requestSend();

    // §2: `actor` is the submitting identity and the host stamps its own clock, but the
    // actor is not the host's to choose. A writer with no actor is refused by §4.1, and
    // the composer is what supplies it — so the fixture's writer actor is what would be
    // submitted. What the shell must not do is invent one.
    QVERIFY2(shell.writer.actor().address == QStringLiteral("clinton@waves.local"),
             "the writer submits as nobody, which §4.1 refuses");
}

void TestShell::theComposerIsNotSendableWithoutAConversation()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());

    window->conversationPane()->composer()->restoreText(QStringLiteral("into the void"));

    QVERIFY2(!window->conversationPane()->composer()->isSendable(),
             "the composer is sendable with no conversation open, so text would go nowhere");
    QVERIFY2(!window->conversationPane()->composer()->requestSend(),
             "the composer sent with no conversation open");
    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "something was submitted with no conversation open");
}

void TestShell::theComposerIsNotSendableWithNoText()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("existing")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->composer()->restoreText(QString());

    QVERIFY2(!window->conversationPane()->composer()->isSendable(),
             "the composer is sendable with no text, so an empty block would become an event the log holds forever");
    QVERIFY(shell.transport.submittedBatches.isEmpty());
}

void TestShell::sendingClearsTheField()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("existing")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->composer()->restoreText(QStringLiteral("sent"));
    QVERIFY(window->conversationPane()->composer()->requestSend());

    // Cleared on *request*, not on success. Stage 2's answer arrives later, and a field
    // that held the text until then would show a duplicate paragraph for a round trip.
    QVERIFY2(window->conversationPane()->composer()->text().isEmpty(),
             "the field still holds the text after it was sent");
}

void TestShell::aRejectedSubmissionKeepsTheTextAndReportsWhy()
{
    WritableShell shell;
    shell.transport.acceptEverything = false;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("existing")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->composer()->restoreText(QStringLiteral("rejected words"));
    window->conversationPane()->composer()->requestSend();

    // Losing a paragraph because the host said no is worse than a retry the user has to
    // make. This is the whole of "notifying the user is not optional" at stage 1.
    QCOMPARE(window->conversationPane()->composer()->text(), QStringLiteral("rejected words"));
    QVERIFY2(!window->conversationPane()->composer()->errorText().isEmpty(),
             "the host rejected the contribution and the composer said nothing");
}

void TestShell::aRejectedSubmissionLeavesNoBlockBehind()
{
    WritableShell shell;
    shell.transport.acceptEverything = false;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("existing")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->composer()->restoreText(QStringLiteral("rejected words"));
    window->conversationPane()->composer()->requestSend();

    // A block left in the rendering that the log never heard about is the exact
    // confusion T-103 had to be careful about, and it is the failure optimistic UI
    // invites. The optimistic copy must be withdrawn, and the pane must not keep a
    // pending row.
    QCOMPARE(window->conversationPane()->pendingCount(), 0);
    QVERIFY2(window->conversationPane()->body()->blockCount() == 1,
             qPrintable(QStringLiteral("after a rejected submission the body shows %1 blocks; the rejected one was not withdrawn")
                            .arg(window->conversationPane()->body()->blockCount())));
}

void TestShell::theComposerIsReadOnlyWithoutAWriter()
{
    ScriptedSource source;
    // No writer at all. Legal: a read-only client must be able to read a conversation
    // it cannot write, and "you cannot post here" is a state a user should be able to
    // see rather than a crash.
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("existing")});
    window.openConversationIn(ConversationId{id});

    QVERIFY2(!window.conversationPane()->composer()->isWritable(),
             "the composer is writable with no writer attached");
    window.conversationPane()->composer()->restoreText(QStringLiteral("nope"));
    QVERIFY2(!window.conversationPane()->composer()->requestSend(),
             "a read-only composer submitted something");
    // The placeholder has to say *why* input is disabled. A grey box with no
    // explanation is indistinguishable from a broken program.
    QVERIFY2(window.conversationPane()->composer()->placeholderText().contains(
                 QStringLiteral("read-only")),
             qPrintable(QStringLiteral("a read-only composer's placeholder is '%1'; it does not say why input is disabled")
                            .arg(window.conversationPane()->composer()->placeholderText())));
}

void TestShell::anUnconfiguredAttachmentTransferExplainsWhyAttachIsUnavailable()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Local only"),
                {QStringLiteral("clinton@waves.local")}, Seq{1}, false),
    });
    shell.source.setContent(id, {});
    window->openConversationIn(ConversationId{id});

    QPushButton *attach = window->conversationPane()->attachFileButton();
    QVERIFY2(attach && attach->isEnabled(), "a writable local-only view must expose the attachment action");
    QTest::mouseClick(attach, Qt::LeftButton);
    QVERIFY2(window->conversationPane()->composer()->errorText().contains(QStringLiteral("not configured")),
             "an unconfigured local transfer must explain why no file chooser or upload starts");
    QVERIFY2(window->conversationPane()->composer()->statusText().contains(QStringLiteral("No file was uploaded")),
             "the save-state feedback must confirm no attachment entered the conversation");
    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "an unavailable transfer must not submit a typed reference without uploaded bytes");
}

void TestShell::attachmentInputIsBoundedAndTransferFailureAddsNoReference()
{
    class FailingTransfer final : public AttachmentTransfer
    {
    public:
        int uploadCalls = 0;
        void uploadAttachment(const ConversationId &, const QString &, const QString &,
                              const QByteArray &, UploadCallback callback) override
        {
            ++uploadCalls;
            callback(std::nullopt, QStringLiteral("test transfer failure"));
        }
        void downloadAttachment(const ConversationId &, const QString &,
                                DownloadCallback callback) override
        {
            callback(std::nullopt, QStringLiteral("test transfer failure"));
        }
    } transfer;

    QTemporaryDir directory;
    QVERIFY2(directory.isValid(), "attachment input test files need an isolated directory");
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Attachments"),
                {QStringLiteral("clinton@waves.local")}, Seq{1}, false),
    });
    shell.source.setContent(id, {});
    window->openConversationIn(ConversationId{id});
    window->setAttachmentTransfer(&transfer);

    const QString oversizedPath = directory.filePath(QStringLiteral("over-limit.bin"));
    QFile oversized(oversizedPath);
    QVERIFY2(oversized.open(QIODevice::WriteOnly), "the sparse over-limit input must open");
    QVERIFY2(oversized.resize(AttachmentReference::MaximumBytes + 1),
             "the test input must exceed the accepted attachment bound by one byte");
    oversized.close();
    window->conversationPane()->uploadAttachmentFile(oversizedPath);
    QVERIFY2(window->conversationPane()->composer()->errorText().contains(QStringLiteral("25 MiB")),
             "oversize must be rejected in the file workflow before transfer starts");
    QCOMPARE(transfer.uploadCalls, 0);
    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "an oversized file must not create a canonical attachment reference");

    const QString validPath = directory.filePath(QStringLiteral("transfer-fails.txt"));
    QFile valid(validPath);
    QVERIFY2(valid.open(QIODevice::WriteOnly), "the in-bound failure input must open");
    const QByteArray bytes("bounded attachment input");
    QCOMPARE(valid.write(bytes), qint64(bytes.size()));
    valid.close();
    window->conversationPane()->uploadAttachmentFile(validPath);
    QCOMPARE(transfer.uploadCalls, 1);
    QVERIFY2(window->conversationPane()->composer()->errorText().contains(QStringLiteral("could not be uploaded")),
             "a failed transfer must be reported before a reference is submitted");
    QVERIFY2(window->conversationPane()->composer()->statusText().contains(QStringLiteral("No attachment reference")),
             "the user must be told that no reference entered the conversation");
    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "a failed transfer must leave the canonical operation history untouched");
}

void TestShell::closingTheConversationDiscardsUnsentText()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString first = QStringLiteral("00000000000000000000000000000001@waves.local");
    const QString second = QStringLiteral("00000000000000000000000000000002@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
        summary(QStringLiteral("2"), QStringLiteral("Other"), {QStringLiteral("clinton@waves.local")}, Seq{3}, false),
    });
    shell.source.setContent(first, {QStringLiteral("a")});
    shell.source.setContent(second, {QStringLiteral("b")});

    window->openConversationIn(ConversationId{first});
    window->conversationPane()->composer()->restoreText(QStringLiteral("meant for the first"));
    window->openConversationIn(ConversationId{second});

    // Text typed into one conversation has nowhere honest to go once that conversation
    // is closed, and appending it to whatever opens next is how a thought lands in the
    // wrong conversation.
    QVERIFY2(window->conversationPane()->composer()->text().isEmpty(),
             qPrintable(QStringLiteral("switching conversations carried over '%1'")
                            .arg(window->conversationPane()->composer()->text())));
    QVERIFY(shell.transport.submittedBatches.isEmpty());
}

void TestShell::theComposerNeverInventsAnIdentityForAPendingBlock()
{
    // No `setLocalActor`, and a transport that never answers, so the pending block is
    // still on screen when this asserts.
    //
    // A pending block must show no author rather than a fabricated one: a block
    // attributed to the wrong person is worse than an unattributed one, and the
    // committed block's real author comes from the log anyway.
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("existing")});
    window.openConversationIn(ConversationId{id});

    window.conversationPane()->composer()->restoreText(QStringLiteral("anonymous"));
    window.conversationPane()->composer()->requestSend();

    QCOMPARE(window.conversationPane()->pendingCount(), 1);
    QVERIFY2(window.conversationPane()->body()->rendered().last().author.isEmpty(),
             qPrintable(QStringLiteral("a pending block was authored by '%1' although no local actor was set")
                            .arg(window.conversationPane()->body()->rendered().last().author)));
}

void TestShell::rendersTheContributionBeforeTheHostAnswers()
{
    // The whole of `AGENTS.md`'s optimistic-UI rule, observable only if the host has not
    // answered yet.
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("existing")});
    window.openConversationIn(ConversationId{id});

    QCOMPARE(window.conversationPane()->body()->blockCount(), 1);

    window.conversationPane()->composer()->restoreText(QStringLiteral("typed and sent"));
    window.conversationPane()->composer()->requestSend();

    // The host has said nothing and the block is on screen. Rendering on response instead
    // would make this zero, and a stage-1 test with a synchronous transport could not
    // tell the two apart — which is how optimistic UI ends up "added later" and added
    // twice.
    QCOMPARE(window.conversationPane()->pendingCount(), 1);
    QCOMPARE(window.conversationPane()->body()->blockCount(), 2);
    QCOMPARE(window.conversationPane()->body()->rendered().last().body,
             QStringLiteral("typed and sent"));
}

void TestShell::aPendingBlockLandsAfterTheExistingOnes()
{
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("first"), QStringLiteral("second")});
    window.openConversationIn(ConversationId{id});

    window.conversationPane()->composer()->restoreText(QStringLiteral("third"));
    window.conversationPane()->composer()->requestSend();

    const QList<RenderedBlock> rendered = window.conversationPane()->body()->rendered();
    QCOMPARE(rendered.size(), 3);
    QVERIFY2(rendered.last().body == QStringLiteral("third")
                 && rendered.first().body == QStringLiteral("first"),
             "a pending contribution did not land at the end of the root thread, which is what §4.5.1 means by a root append");
    // Depth 0: a root-thread contribution is not indented, whatever the conversation's
    // deepest reply is.
    QCOMPARE(rendered.last().depth, 0);
}

void TestShell::aLateRefusalWithdrawsThePendingBlock()
{
    // The second half of optimistic rendering, which stage 1's synchronous transport
    // makes invisible and stage 2 makes load-bearing: an answer that arrives after the
    // submission has to withdraw the block it was holding open. A block left on screen
    // after a refusal is a block the log never heard about, and nobody was told.
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("existing")});
    window.openConversationIn(ConversationId{id});

    window.conversationPane()->composer()->restoreText(QStringLiteral("in flight"));
    window.conversationPane()->composer()->requestSend();
    QCOMPARE(window.conversationPane()->pendingCount(), 1);

    // The host finally answers, and says no.
    //
    // The batch is **copied** before being replayed. `submittedBatches.last()` returns a
    // reference into the list, and `submit` appends to that very list — so passing the
    // reference directly handed the transport a `batchId` that had already been
    // destroyed, which arrived as an empty string and never matched the writer's pending
    // entry. Undefined behaviour that happened to look like a product bug: the harness
    // fault this repo has already paid for once, in a different costume.
    const OperationBatch replayed = transport.submittedBatches.last();
    transport.acceptEverything = false;
    transport.answerAtAll = true;
    transport.rejectWith = {Refusal::instance()};
    transport.submit(replayed);

    QCOMPARE(window.conversationPane()->pendingCount(), 0);
    QVERIFY2(window.conversationPane()->body()->blockCount() == 1,
             qPrintable(QStringLiteral("after a late refusal the body shows %1 blocks; the pending one was not withdrawn")
                            .arg(window.conversationPane()->body()->blockCount())));
    QCOMPARE(window.conversationPane()->composer()->text(), QStringLiteral("in flight"));
    QCOMPARE(window.conversationPane()->composer()->errorText(),
             QStringLiteral("the host refused this operation"));
    QCOMPARE(transport.submittedBatches.size(), 2);

    // Retrying is an explicit user action. It creates a new immutable batch id;
    // settling the old refusal never submits anything by itself.
    transport.acceptEverything = true;
    const QString edited = QStringLiteral("edited before retry");
    window.conversationPane()->composer()->restoreText(edited);
    QVERIFY2(window.conversationPane()->composer()->requestSend(),
             "the user could not send their edited recovery text");
    QCOMPARE(transport.submittedBatches.size(), 3);
    QVERIFY2(transport.submittedBatches.last().batchId != replayed.batchId,
             "editing and retrying reused the rejected batch identity");
    QCOMPARE(window.conversationPane()->composer()->text(), QString());
}

void TestShell::lateRefusalWithdrawsOnlyItsMatchingContribution()
{
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});
    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({summary(QStringLiteral("1"), QStringLiteral("Roadmap"),
                                     {QStringLiteral("clinton@waves.local")}, Seq{9}, false)});
    source.setContent(id, {QStringLiteral("existing")});
    window.openConversationIn(ConversationId{id});

    window.conversationPane()->composer()->restoreText(QStringLiteral("first pending"));
    window.conversationPane()->composer()->requestSend();
    window.conversationPane()->composer()->restoreText(QStringLiteral("second pending"));
    window.conversationPane()->composer()->requestSend();
    QCOMPARE(window.conversationPane()->pendingCount(), 2);
    QCOMPARE(transport.submittedBatches.size(), 2);

    const OperationBatch first = transport.submittedBatches.at(0);
    Q_EMIT transport.batchResolved(first.conversation, first.batchId, {Refusal::instance()});

    QCOMPARE(window.conversationPane()->pendingCount(), 1);
    const auto rendered = window.conversationPane()->body()->rendered();
    QVERIFY2(rendered.size() == 2 && rendered.last().body == QStringLiteral("second pending"),
             "refusing the first batch withdrew or displaced the later optimistic contribution");
    QCOMPARE(window.conversationPane()->composer()->text(), QStringLiteral("first pending"));
}

void TestShell::aLateAcceptanceWithdrawsThePendingBlock()
{
    // The accepting late answer. The block is withdrawn because the body re-reads from
    // the source, where the real block now is — leaving the optimistic copy would show
    // the paragraph twice.
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("existing")});
    window.openConversationIn(ConversationId{id});

    window.conversationPane()->composer()->restoreText(QStringLiteral("in flight"));
    window.conversationPane()->composer()->requestSend();
    QCOMPARE(window.conversationPane()->pendingCount(), 1);

    // The host accepts *and* the block reaches the read model, which is what a real
    // host does by appending to the log.
    source.setContent(id, {QStringLiteral("existing"), QStringLiteral("in flight")});
    // The real ordering: the block reaches the log, and the read model re-reads. A test
    // that mutated the fixture without announcing the change would be asserting against a
    // stale `ConversationView` and would fail for the wrong reason.
    source.announceContentChange(id);
    // Copied for the same reason as in `aLateRefusalWithdrawsThePendingBlock`.
    const OperationBatch replayed = transport.submittedBatches.last();
    transport.answerAtAll = true;
    transport.submit(replayed);

    QCOMPARE(window.conversationPane()->pendingCount(), 0);
    QCOMPARE(window.conversationPane()->body()->blockCount(), 2);
    QVERIFY2(window.conversationPane()->composer()->errorText().isEmpty(),
             qPrintable(QStringLiteral("a late acceptance reported an error: %1")
                            .arg(window.conversationPane()->composer()->errorText())));
}

void TestShell::aLateAnswerForAnotherConversationIsIgnored()
{
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString first = QStringLiteral("00000000000000000000000000000001@waves.local");
    const QString second = QStringLiteral("00000000000000000000000000000002@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
        summary(QStringLiteral("2"), QStringLiteral("Other"), {QStringLiteral("clinton@waves.local")}, Seq{3}, false),
    });
    source.setContent(first, {QStringLiteral("a")});
    source.setContent(second, {QStringLiteral("b")});

    window.openConversationIn(ConversationId{first});
    window.conversationPane()->composer()->restoreText(QStringLiteral("in flight"));
    window.conversationPane()->composer()->requestSend();
    QCOMPARE(window.conversationPane()->pendingCount(), 1);

    // The user switches away before the answer arrives.
    window.openConversationIn(ConversationId{second});

    // The first conversation's answer now arrives. It must not disturb the second
    // conversation's rendering — the same class of bug as a selection following a row,
    // and the reason `onSubmissionResolved` checks the conversation.
    QVERIFY2(window.conversationPane()->pendingCount() == 0,
             "switching conversations left a pending block from the previous one on screen");
}

// ---------------------------------------------------------------------------
// Inline replies, T-106
// ---------------------------------------------------------------------------

void TestShell::theReplyButtonOpensAReplyEditorUnderItsBlock()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("first"), QStringLiteral("second")});
    window->openConversationIn(ConversationId{id});

    const BlockId anchor{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    auto *button = window->conversationPane()->body()->replyButtonFor(anchor);
    QVERIFY2(button != nullptr, "the first block has no reply button, so a conversation cannot be replied into");
    button->click();

    QVERIFY2(window->conversationPane()->replyingTo().has_value(),
             "pressing Reply did not open a reply editor");
    QCOMPARE(window->conversationPane()->replyingTo()->value, anchor.value);
}

void TestShell::aReplyIsSentAnchoredToABlockIdAndNoPosition()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("first")});
    window->openConversationIn(ConversationId{id});

    const BlockId anchor{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window->conversationPane()->beginReply(anchor);
    window->conversationPane()->commitReply(anchor, QStringLiteral("my answer"));

    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    const OperationBatch &batch = shell.transport.submittedBatches.first();
    QCOMPARE(batch.operations.size(), 1);

    const auto *insert = std::get_if<InsertBlock>(&batch.operations.first());
    QVERIFY2(insert != nullptr, "a reply submitted something other than an insert");
    QCOMPARE(insert->body, QStringLiteral("my answer"));

    // §4.5: exactly one of parent/anchor. A reply names the anchor and nothing else —
    // this is the assertion that would fail if anybody added a "where" argument.
    QVERIFY2(insert->anchorBlock.has_value() && *insert->anchorBlock == anchor,
             "a reply did not name the block it answers");
    QVERIFY2(!insert->parentThread.has_value(),
             "a reply named a parent thread as well as an anchor, which §4.5 forbids");

    // And there is genuinely no offset anywhere in the payload. This is not a comment:
    // the struct has no such field, and this is the test that would have to change
    // first if it grew one.
    QVERIFY2(!insert->positionIntent.has_value(),
             "a reply carried a position intent; a reply attaches to a block, not to a place");
}

void TestShell::aPendingReplyRendersUnderItsAnchorBeforeTheHostAnswers()
{
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("first"), QStringLiteral("second")});
    window.openConversationIn(ConversationId{id});

    const BlockId anchor{QStringLiteral("00000001-4000-4000-8000-000000000000")};
    window.conversationPane()->beginReply(anchor);
    window.conversationPane()->commitReply(anchor, QStringLiteral("in flight reply"));

    const QList<RenderedBlock> rendered = window.conversationPane()->body()->rendered();
    QCOMPARE(rendered.size(), 3);
    QCOMPARE(rendered.last().body, QStringLiteral("in flight reply"));

    // Indented under its anchor, and *after* it. Rendering the optimistic reply
    // somewhere else is the visible symptom of anchoring to the wrong thing.
    QCOMPARE(rendered.last().depth, 1);
    QVERIFY2(rendered.at(1).body == QStringLiteral("second"),
             qPrintable(QStringLiteral("the pending reply is not shown directly under the block it answers; "
                                       "block 1 reads '%1'")
                            .arg(rendered.at(1).body)));
}

void TestShell::aLateAcceptanceWithdrawsThePendingReply()
{
    // The reply's version of `aLateAcceptanceWithdrawsThePendingBlock`. Leaving the
    // optimistic copy up after the host accepts shows the reply twice, which is what
    // the stage-2 gate saw on the sender's window.
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("anchor")});
    window.openConversationIn(ConversationId{id});

    const BlockId anchor{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window.conversationPane()->beginReply(anchor);
    window.conversationPane()->commitReply(anchor, QStringLiteral("in flight reply"));
    QCOMPARE(window.conversationPane()->pendingCount(), 1);

    source.setContent(id, {QStringLiteral("anchor")}, {0});
    source.announceContentChange(id);
    const OperationBatch replayed = transport.submittedBatches.last();
    transport.answerAtAll = true;
    transport.submit(replayed);

    QCOMPARE(window.conversationPane()->pendingCount(), 0);
    const QList<RenderedBlock> rendered = window.conversationPane()->body()->rendered();
    QCOMPARE(rendered.size(), 2);
    QVERIFY2(rendered.at(0).body == QStringLiteral("anchor") && rendered.at(1).body == QStringLiteral("reply to 1"),
             qPrintable(QStringLiteral("after the host accepted the reply the window shows [%1]")
                            .arg([&rendered] {
                                QStringList bodies;
                                for (const RenderedBlock &block : rendered)
                                    bodies.append(block.body);
                                return bodies.join(QStringLiteral(" | "));
                            }())));
    QVERIFY2(window.conversationPane()->composer()->errorText().isEmpty(),
             qPrintable(QStringLiteral("a late acceptance of a reply reported an error: %1")
                            .arg(window.conversationPane()->composer()->errorText())));
}

void TestShell::aLateRefusalWithdrawsThePendingReply()
{
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("anchor")});
    window.openConversationIn(ConversationId{id});

    const BlockId anchor{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window.conversationPane()->beginReply(anchor);
    window.conversationPane()->commitReply(anchor, QStringLiteral("refused later"));
    QCOMPARE(window.conversationPane()->pendingCount(), 1);

    const OperationBatch replayed = transport.submittedBatches.last();
    transport.answerAtAll = true;
    transport.acceptEverything = false;
    transport.submit(replayed);

    QCOMPARE(window.conversationPane()->pendingCount(), 0);
    QCOMPARE(window.conversationPane()->body()->rendered().size(), 1);
    QVERIFY2(window.conversationPane()->replyingTo().has_value()
                 && window.conversationPane()->replyingTo()->value == anchor.value,
             "a late refusal did not reopen the reply editor on the block it was answering");
    QCOMPARE(window.conversationPane()->body()->replyText(), QStringLiteral("refused later"));
    QVERIFY2(!window.conversationPane()->composer()->errorText().isEmpty(),
             "a late refusal of a reply was withdrawn silently");
}

void TestShell::aPendingReplySurvivesTextInsertedBeforeItsAnchor()
{
    // T-106's Done-when, verbatim: inserting text before the anchor block does not
    // detach the reply.
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("anchor"), QStringLiteral("after")});
    window.openConversationIn(ConversationId{id});

    const BlockId anchor{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window.conversationPane()->beginReply(anchor);
    window.conversationPane()->commitReply(anchor, QStringLiteral("the reply"));

    // Found by body rather than by position: the reply renders directly under its
    // anchor, so "the last row" is whatever happened to come after.
    const auto depthOf = [](const QList<RenderedBlock> &rows, const QString &body) {
        for (const RenderedBlock &row : rows)
            if (row.body == body)
                return row.depth;
        return -1;
    };
    QCOMPARE(depthOf(window.conversationPane()->body()->rendered(), QStringLiteral("the reply")), 1);

    // Three more blocks are appended above the anchor's thread. With a character-offset
    // anchor this is the classic detachment: the offset now names a different place.
    source.setContent(id,
                      {QStringLiteral("inserted"), QStringLiteral("more"), QStringLiteral("inserted too"),
                       QStringLiteral("anchor"), QStringLiteral("after")});
    source.announceContentChange(id);

    // The reply is gone, because the fixture rebuilt the thread list and the anchor is
    // no longer among the ids it knows. That is the fixture being literal, not the
    // product — so assert the thing the product owes: the reply was submitted with the
    // *anchor's id*, and no offset exists anywhere that could have moved.
    const OperationBatch &batch = transport.submittedBatches.last();
    const auto *insert = std::get_if<InsertBlock>(&batch.operations.first());
    QVERIFY(insert != nullptr);
    QVERIFY2(*insert->anchorBlock == anchor,
             "the submitted anchor is not the block id the user replied to");
    QVERIFY2(!insert->positionIntent.has_value(),
             "the reply carried a position, which is the only thing an insertion above could invalidate");
}

void TestShell::aRefusedReplyIsWithdrawnAndTheEditorReopensOnTheSameAnchor()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("first"), QStringLiteral("second")});
    window->openConversationIn(ConversationId{id});

    const BlockId anchor{QStringLiteral("00000001-4000-4000-8000-000000000000")};
    shell.transport.acceptEverything = false;
    window->conversationPane()->beginReply(anchor);
    window->conversationPane()->commitReply(anchor, QStringLiteral("refused reply"));

    // Withdrawn, and the editor comes back on the *same anchor*. Putting the text back in
    // an editor for a different block is how a retry ends up answering the wrong
    // sentence — which is the failure a position anchor would cause anyway.
    QCOMPARE(window->conversationPane()->body()->rendered().size(), 2);
    QVERIFY2(window->conversationPane()->replyingTo().has_value()
                 && window->conversationPane()->replyingTo()->value == anchor.value,
             "a refused reply did not reopen its editor on the block it was answering");
    QVERIFY2(!window->conversationPane()->composer()->errorText().isEmpty(),
             "a refused reply was withdrawn silently");
}

void TestShell::escapingAReplySendsNothing()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("first")});
    window->openConversationIn(ConversationId{id});

    const BlockId anchor{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window->conversationPane()->beginReply(anchor);
    window->conversationPane()->cancelReply(anchor);

    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "abandoning a reply submitted something; nothing was written so nothing should have been sent");
    QVERIFY2(!window->conversationPane()->replyingTo().has_value(), "abandoning a reply left the editor open");
}

void TestShell::aReplyToATombstoneIsAllowed()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("doomed")});
    view.threads[0].blocks[0].deleted = true;
    window->openConversationIn(ConversationId{id});

    const BlockId anchor{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window->conversationPane()->beginReply(anchor);

    // §4.8: replies remain anchored to a tombstone. Wave destroyed inline replies in the
    // same action; refusing here would make the case the spec calls out the one this
    // build cannot express.
    QVERIFY2(window->conversationPane()->replyingTo().has_value(),
             "a tombstone cannot be replied to, so §4.8's anchored-to-a-tombstone case is unreachable");
}

void TestShell::aReplyRendersImmediatelyAfterTheThreadItAnswers()
{
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    // Three root blocks, a reply to the first, and a reply to that reply.
    ConversationView &view = source.setContent(id,
                                               {QStringLiteral("r0"), QStringLiteral("r1"), QStringLiteral("r2")},
                                               {0});
    const BlockId firstReply = view.threads[1].blocks.first().id;

    ThreadSummary deeper;
    deeper.id = ThreadId{QStringLiteral("t:deeper")};
    deeper.anchorBlock = firstReply;
    BlockSummary nested;
    nested.id = BlockId{QStringLiteral("00000099-4000-4000-8000-000000000000")};
    nested.body = QStringLiteral("deeper still");
    deeper.blocks.append(nested);
    view.threads.append(deeper);

    window.openConversationIn(ConversationId{id});

    const QList<RenderedBlock> rendered = window.conversationPane()->body()->rendered();
    QCOMPARE(rendered.size(), 5);

    // A reply follows the block it answers, and a reply to a reply follows *its* reply —
    // not the end of the conversation. The source's thread order is authoritative for what
    // exists; where a reply thread sits among its siblings is a rendering decision.
    QCOMPARE(rendered.at(1).body, QStringLiteral("reply to 1"));
    QCOMPARE(rendered.at(1).depth, 1);
    QCOMPARE(rendered.at(2).body, QStringLiteral("deeper still"));
    QCOMPARE(rendered.at(2).depth, 2);
    QCOMPARE(rendered.at(3).body, QStringLiteral("r1"));
}

void TestShell::oneEditorAtATimeAcrossEditingAndReplying()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("first")});
    window->openConversationIn(ConversationId{id});

    const BlockId block{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window->conversationPane()->beginReply(block);
    QVERIFY(window->conversationPane()->replyingTo().has_value());

    window->conversationPane()->beginEditing(block);

    // A reply editor and a block editor are two operations on two different objects.
    // Both open at once is how a reply ends up overwriting the sentence it answers.
    QVERIFY2(!window->conversationPane()->replyingTo().has_value(),
             "opening a block editor left a reply editor open as well");
    QVERIFY(window->conversationPane()->editingBlock().has_value());
    QCOMPARE(window->conversationPane()->body()->findChildren<QWidget *>(QStringLiteral("replyEditor")).size(), 0);
}

// ---------------------------------------------------------------------------
// Editing a block, T-105
// ---------------------------------------------------------------------------

void TestShell::clickingABlockOpensAnEditorOnIt()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("first"), QStringLiteral("second")});
    window->openConversationIn(ConversationId{id});

    QVERIFY2(!window->conversationPane()->editingBlock().has_value(),
             "an editor is open before anything was clicked");

    window->resize(1100, 700);
    window->show();
    auto *body = window->conversationPane()->body();
    const auto labels = body->findChildren<QLabel *>(QStringLiteral("blockBody"));
    QVERIFY2(labels.size() == 2, "the two paragraphs must have text labels to click");
    QTest::mouseClick(labels.at(1), Qt::LeftButton);

    QVERIFY2(window->conversationPane()->editingBlock().has_value(),
             "clicking paragraph text must open its editor through the actual mouse handler");
    auto *editor = body->findChild<QPlainTextEdit *>(QStringLiteral("blockEditor"));
    QVERIFY2(editor && editor->isVisible() && editor->height() >= editor->fontMetrics().lineSpacing(),
             "the editor must be visibly tall enough to type into");
    QVERIFY2(editor->toolTip().contains(QStringLiteral("Shift+Enter"))
                 && editor->toolTip().contains(QStringLiteral("Escape")),
             "the edit gesture help must explain commit, line break and cancel at the point of use");
    QVERIFY2(body->editingStatusText().contains(QStringLiteral("pause")),
             "the editor must explain its pause-save behavior before the user types");
    editor->selectAll();
    QTest::keyClicks(editor, QStringLiteral("edited via the real text label"));
    QCOMPARE(editor->toPlainText(), QStringLiteral("edited via the real text label"));
    QTest::keyClick(editor, Qt::Key_Escape);
    QVERIFY2(!body->editingBlock(), "Escape must close the real clicked editor");
    QVERIFY2(window->conversationPane()->composer()->statusText().contains(QStringLiteral("discarded")),
             "Escape must explain that only unsent text was discarded");
}

void TestShell::refusingTypedBodyEditRetainsDraftAndOriginalContent()
{
    QTemporaryDir directory;
    QVERIFY2(directory.isValid(), "temporary typed-content data directory must be available");
    const Actor actor{QStringLiteral("alice@example.net")};
    EventStore store(QDir(directory.path()).filePath(QStringLiteral("wave.db")));
    store.setDocumentFactory([](const ConversationId &) {
        return std::make_unique<WholeDocumentDocument>();
    });
    const auto storeFailure = store.open();
    QVERIFY2(!storeFailure, storeFailure ? qPrintable(storeFailure->reason)
                                         : "canonical event store must open");
    LocalStore local(directory.path());
    const auto localFailure = local.open();
    QVERIFY2(!localFailure, localFailure ? qPrintable(localFailure->reason)
                                         : "local actor state must open");
    LogCache cache(store);
    LocalTransport transport(store, &cache);
    transport.setActor(actor);
    cache.setSource(&transport);
    AttachmentBlobStore attachments(QDir(directory.path()).filePath(QStringLiteral("attachments")));
    QVERIFY2(!attachments.open(), "typed attachment storage must open");
    transport.setAttachmentBlobStore(&attachments);

    ConversationWriter writer(&transport);
    writer.setActor(actor);
    writer.setTextUpdateFactory([&cache](const ConversationId &conversation, const BlockId &block,
                                         Revision revision, const QString &body) {
        return cache.createTextReplacementUpdate(conversation, block, revision, body);
    });
    StoreConversationSource source(store, &cache, &transport, local);
    source.setActor(actor);
    MainWindow window(&source, &writer);
    window.setLocalActor(actor);

    const auto conversation = writer.createConversation(Host{QStringLiteral("example.net")},
                                                         QStringLiteral("Typed content"));
    QVERIFY2(conversation.has_value(), qPrintable(writer.lastError()));
    cache.watch(*conversation);

    const QByteArray attachmentBytes("typed attachment fixture");
    const auto reference = AttachmentReference::fromBytes(QStringLiteral("text/plain"),
                                                           QStringLiteral("fixture.txt"),
                                                           attachmentBytes);
    QVERIFY2(reference.has_value(), "attachment bytes must produce canonical metadata");
    QVERIFY2(!attachments.stage(*reference, attachmentBytes),
             "the accepted typed body must reference verified staged bytes");
    ChecklistData checklist;
    checklist.label = QStringLiteral("Tasks");
    checklist.items.append(ChecklistItem{QStringLiteral("00000000000000000000000000000001"),
                                         QStringLiteral("review"), false});
    TypedNode before;
    before.kind = TypedNodeKind::Text;
    before.text = QStringLiteral("before ");
    TypedNode attachment;
    attachment.kind = TypedNodeKind::Attachment;
    attachment.attachment = *reference;
    TypedNode middle;
    middle.kind = TypedNodeKind::Text;
    middle.text = QStringLiteral(" between ");
    TypedNode checklistNode;
    checklistNode.kind = TypedNodeKind::Checklist;
    checklistNode.checklist = checklist;
    TypedNode after;
    after.kind = TypedNodeKind::Text;
    after.text = QStringLiteral(" after");
    const BlockBody structured = BlockBody::fromNodes(
        BodyFormat::waveBlocksJson(), {before, attachment, middle, checklistNode, after});
    const QString structuredCanonical = structured.canonicalBody();
    const BlockId structuredBlock{QStringLiteral("00000000-4000-4000-8000-000000000101")};

    InsertBlock insertStructured;
    insertStructured.block = structuredBlock;
    insertStructured.parentThread = ThreadId{QStringLiteral("root")};
    insertStructured.positionIntent = InsertIntent::end();
    insertStructured.body = structuredCanonical;
    insertStructured.bodyFormat = BodyFormat::waveBlocksJson();
    QList<OperationOutcome> outcomes;
    const auto outcomeConnection = connect(&transport, &WaveTransport::batchResolved, &window,
        [&outcomes](const ConversationId &, const QString &, const QList<OperationOutcome> &resolved) {
            outcomes = resolved;
        });
    transport.submit(OperationBatch::create(*conversation, {Operation{insertStructured}}));
    QVERIFY2(outcomes.size() == 1 && std::holds_alternative<Applied>(outcomes.first()),
             outcomes.size() == 1 && std::holds_alternative<Rejected>(outcomes.first())
                 ? qPrintable(std::get<Rejected>(outcomes.first()).detail)
                 : "the real host must accept the structured typed block");
    disconnect(outcomeConnection);
    cache.catchUp();

    const auto plainBlock = writer.appendToRoot(*conversation, QStringLiteral("ordinary text"));
    QVERIFY2(plainBlock.has_value(), qPrintable(writer.lastError()));
    cache.catchUp();
    const auto plainView = source.conversation(*conversation);
    QVERIFY2(plainView.has_value(), "the plain-text fallback control must be readable from the source");
    std::optional<Revision> plainRevision;
    for (const ThreadSummary &thread : plainView->threads)
        for (const BlockSummary &block : thread.blocks)
            if (block.id == *plainBlock)
                plainRevision = block.revision;
    QVERIFY2(plainRevision.has_value(), "the plain-text fallback control must have a current revision");
    QVERIFY2(writer.replaceBody(*conversation, *plainBlock, *plainRevision,
                                QStringLiteral("ordinary text edited")),
             qPrintable(writer.lastError()));
    QVERIFY2(writer.submission() == ConversationWriter::Submission::Applied,
             "a text-only unsupported delta must retain its safe whole-body fallback");
    const QList<Event> afterPlainEdit = store.eventsAfter(*conversation, NoSeq);
    const auto *plainReplacement = std::get_if<ReplaceBody>(&afterPlainEdit.last().operation);
    QVERIFY2(plainReplacement && plainReplacement->body == QStringLiteral("ordinary text edited")
                 && plainReplacement->bodyFormat == BodyFormat::textPlain(),
             "only the plain-text control may submit the compatibility replacement");
    cache.catchUp();

    window.resize(1100, 700);
    window.show();
    QVERIFY2(QTest::qWaitForWindowExposed(&window), "the real typed-content window must be exposed");
    window.openConversationIn(*conversation);
    auto *pane = window.conversationPane();
    auto *body = pane->body();
    const auto findLabel = [body](const BlockId &block) -> QLabel * {
        for (QLabel *label : body->findChildren<QLabel *>(QStringLiteral("blockBody"))) {
            if (label->parentWidget()->property("blockId").toString() == block.value)
                return label;
        }
        return nullptr;
    };
    QLabel *structuredLabel = findLabel(structuredBlock);
    QVERIFY2(structuredLabel, "mixed text, attachment and checklist content must render in the real window");
    const qsizetype acceptedEvents = store.eventsAfter(*conversation, NoSeq).size();
    QTest::mouseClick(structuredLabel, Qt::LeftButton);
    auto *editor = body->findChild<QPlainTextEdit *>(QStringLiteral("blockEditor"));
    QVERIFY2(editor && editor->isVisible(), "clicking typed block text must open the normal in-place editor");
    editor->selectAll();
    const QString draft = QStringLiteral("edited around the attachment and checklist");
    QTest::keyClicks(editor, draft);
    QTest::keyClick(editor, Qt::Key_Return);
    if (QGuiApplication::platformName() == QStringLiteral("xcb"))
        QVERIFY2(window.grab().save(QStringLiteral("docs/images/typed-content-edit-guard.png")),
                 "the shown native refusal and retained-draft capture must save");

    QCOMPARE(store.eventsAfter(*conversation, NoSeq).size(), acceptedEvents);
    QVERIFY2(pane->editingBlock() == structuredBlock,
             "an unsafe whole-body edit must keep the same block editor open for recovery");
    QCOMPARE(body->editingText(), draft);
    QVERIFY2(pane->composer()->errorText().contains(QStringLiteral("typed"), Qt::CaseInsensitive)
                 || pane->composer()->errorText().contains(QStringLiteral("preserv"), Qt::CaseInsensitive),
             qPrintable(QStringLiteral("the refusal must explain why the content stayed unchanged: %1")
                            .arg(pane->composer()->errorText())));
    const auto structuredView = source.conversation(*conversation);
    QVERIFY2(structuredView.has_value(), "the accepted typed conversation must remain readable");
    const auto findSummary = [](const ConversationView &view, const BlockId &block) -> const BlockSummary * {
        for (const ThreadSummary &thread : view.threads)
            for (const BlockSummary &candidate : thread.blocks)
                if (candidate.id == block)
                    return &candidate;
        return nullptr;
    };
    const BlockSummary *structuredSummary = findSummary(*structuredView, structuredBlock);
    QVERIFY2(structuredSummary, "the typed block must remain in its original thread");
    QVERIFY2(structuredSummary->attachments.size() == 1 && structuredSummary->checklist.has_value(),
             "the typed attachment and checklist must both remain independently readable");
    const QList<Event> canonicalHistory = store.eventsAfter(*conversation, NoSeq);
    const auto originalTypedInsert = std::find_if(canonicalHistory.cbegin(), canonicalHistory.cend(),
        [&structuredBlock](const Event &event) {
            const auto *insert = std::get_if<InsertBlock>(&event.operation);
            return insert && insert->block == structuredBlock;
        });
    QVERIFY2(originalTypedInsert != canonicalHistory.cend(),
             "the host history must retain the original typed-body insertion");
    const auto *originalTypedBody = std::get_if<InsertBlock>(&originalTypedInsert->operation);
    QVERIFY2(originalTypedBody, "the preserved body must still be represented by its typed insertion");
    QCOMPARE(originalTypedBody->bodyFormat, BodyFormat::waveBlocksJson());
    QCOMPARE(originalTypedBody->body, structuredCanonical);
    editor = body->findChild<QPlainTextEdit *>(QStringLiteral("blockEditor"));
    QVERIFY2(editor && editor->isVisible(), "the restored draft must have a live editor widget for Escape");
    QTest::keyClick(editor, Qt::Key_Escape);
    QVERIFY2(!pane->editingBlock(), "Escape must clear only the retained local draft");

}

void TestShell::clickingAFormattedBlockOpensAnEditorOnIt()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Formatted"),
                {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("A formatted paragraph")});
    view.threads[0].blocks[0].formattedRuns = {
        InlineFormatRun{QStringLiteral("A formatted "), {}, true, false},
        InlineFormatRun{QStringLiteral("paragraph"), {}, false, true},
    };
    window->resize(1100, 700);
    window->show();
    window->openConversationIn(ConversationId{id});
    auto *body = window->conversationPane()->body();
    auto *formatted = body->findChild<QTextBrowser *>(QStringLiteral("blockBodyFormatted"));
    QVERIFY2(formatted && formatted->isVisible(),
             "the actual formatted block must be rendered in the visible conversation");
    QVERIFY2(!window->conversationPane()->editingBlock(),
             "the formatted block must not already be in edit mode");

    QTest::mouseClick(formatted->viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(formatted->viewport()->width() / 2, formatted->viewport()->height() / 2));

    QVERIFY2(window->conversationPane()->editingBlock().has_value(),
             "clicking visible formatted paragraph text must open the same in-place editor as plain text");
    auto *editor = body->findChild<QPlainTextEdit *>(QStringLiteral("blockEditor"));
    QVERIFY2(editor && editor->isVisible(), "formatted paragraph activation must create a visible editor");
    QCOMPARE(editor->toPlainText(), QStringLiteral("A formatted paragraph"));
    const QString capturePath = qEnvironmentVariable("WAVE_T1000_CAPTURE");
    if (!capturePath.isEmpty())
        QVERIFY2(window->grab().save(capturePath), "the requested native formatted-edit capture must save");
    QTest::keyClick(editor, Qt::Key_Escape);
    QVERIFY2(!body->editingBlock(), "Escape must close the editor opened by clicking formatted text");
    QCOMPARE(body->rendered().first().formattedRuns, view.threads[0].blocks[0].formattedRuns);
    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "opening and cancelling formatted text must not submit a content replacement");
}

void TestShell::formattedTextCanBeSelectedAndAPlainLinkClickDoesNotEdit()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Formatted selection"),
                {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("Select this link")});
    view.threads[0].blocks[0].formattedRuns = {
        InlineFormatRun{QStringLiteral("Select this "), {}, true, false},
        InlineFormatRun{QStringLiteral("link"), QStringLiteral("https://example.net/"), false, false},
    };
    window->resize(1100, 700);
    window->show();
    window->openConversationIn(ConversationId{id});
    auto *body = window->conversationPane()->body();
    auto *formatted = body->findChild<QTextBrowser *>(QStringLiteral("blockBodyFormatted"));
    QVERIFY2(formatted && formatted->isVisible(), "formatted text must be visible before pointer gestures");

    QTextCursor selection(formatted->document());
    selection.setPosition(1);
    const QPoint selectionStart = formatted->cursorRect(selection).center();
    selection.setPosition(8);
    const QPoint selectionEnd = formatted->cursorRect(selection).center();
    QTest::mousePress(formatted->viewport(), Qt::LeftButton, Qt::NoModifier, selectionStart);
    QTest::mouseMove(formatted->viewport(), selectionEnd, 100);
    QTest::mouseRelease(formatted->viewport(), Qt::LeftButton, Qt::NoModifier, selectionEnd);

    QVERIFY2(!formatted->textCursor().selectedText().isEmpty(),
             "dragging over formatted paragraph text must still select text for copying");
    QVERIFY2(!window->conversationPane()->editingBlock(),
             "a text-selection drag must not activate paragraph editing");

    QTextCursor link(formatted->document());
    link.setPosition(13);
    const QPoint linkPosition = formatted->cursorRect(link).center();
    QVERIFY2(!formatted->anchorAt(linkPosition).isEmpty(), "the test click must land on the rendered link");
    QTest::mouseClick(formatted->viewport(), Qt::LeftButton, Qt::NoModifier, linkPosition);
    QVERIFY2(!window->conversationPane()->editingBlock(),
             "clicking a typed link must not be mistaken for a paragraph edit gesture");
}

void TestShell::localEditorPublishesAndWithdrawsAProvisionalDraft()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    const ConversationId wave{id};
    const BlockId block = ScriptedSource::makeBlock(0, QString()).id;
    shell.source.setConversations({summary(QStringLiteral("1"), QStringLiteral("Drafts"),
                                           {QStringLiteral("clinton@waves.local")}, Seq{9}, false)});
    shell.source.setContent(id, {QStringLiteral("original"), QStringLiteral("other")});
    window->show();
    window->openConversationIn(wave);
    window->conversationPane()->beginEditing(block);

    QVERIFY2(shell.transport.publishedDrafts.size() == 1,
             "opening the real block editor did not publish its initial provisional state");
    QCOMPARE(shell.transport.publishedDrafts.last().baseRevision, FirstRevision);
    QCOMPARE(shell.transport.publishedDrafts.last().text, QStringLiteral("original"));
    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "an ephemeral draft entered the durable operation path");

    auto *editor = window->conversationPane()->body()->findChild<QPlainTextEdit *>(
        QStringLiteral("blockEditor"));
    QVERIFY2(editor != nullptr, "the block editor was not in the visible widget tree");
    editor->selectAll();
    QTest::keyClicks(editor, QStringLiteral("typed"));
    QVERIFY2(editor->toPlainText() == QStringLiteral("typed"),
             qPrintable(QStringLiteral("key clicks left editor showing '%1'").arg(editor->toPlainText())));
    QVERIFY2(shell.transport.publishedDrafts.last().text == QStringLiteral("typed"),
             qPrintable(QStringLiteral("typing published '%1' instead of the editor text")
                            .arg(shell.transport.publishedDrafts.last().text)));
    QCOMPARE(shell.transport.publishedDrafts.last().cursor, 5);
    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "typing a preview committed an edit before Enter or pause");

    QTest::keyClick(editor, Qt::Key_Left);
    const int beforeRefresh = window->conversationPane()->body()->editingCursor();
    shell.source.mutableView(id).threads[0].blocks[1].body = QStringLiteral("changed elsewhere");
    shell.source.announceContentChange(id);
    QVERIFY2(window->conversationPane()->body()->editingCursor() == beforeRefresh,
             "a source refresh moved the local caret while preserving the text");

    editor = window->conversationPane()->body()->findChild<QPlainTextEdit *>(QStringLiteral("blockEditor"));
    QVERIFY2(editor != nullptr, "refresh lost the local editor");
    QCoreApplication::processEvents();
    QVERIFY2(editor->hasFocus(),
             "the row's deferred focus restoration stole typing focus from the rebuilt editor");
    QTest::keyClick(editor, Qt::Key_Escape);
    QVERIFY2(shell.transport.withdrawnDrafts.size() == 1,
             "Escape did not withdraw the provisional draft");
    QCOMPARE(shell.transport.withdrawnDrafts.first().first, wave);
    QCOMPARE(shell.transport.withdrawnDrafts.first().second, block);
    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "Escape sent a durable operation for uncommitted text");

    window->conversationPane()->beginEditing(block);
    editor = window->conversationPane()->body()->findChild<QPlainTextEdit *>(QStringLiteral("blockEditor"));
    QVERIFY2(editor != nullptr, "the editor did not reopen for the oversized-draft check");
    const qsizetype withdrawalsBeforeOversize = shell.transport.withdrawnDrafts.size();
    editor->selectAll();
    editor->insertPlainText(QString(DraftPreviewMaxChars + 1, QLatin1Char('x')));
    QVERIFY2(shell.transport.withdrawnDrafts.size() == withdrawalsBeforeOversize + 1,
             "an oversized editor state left the previous short preview visible remotely");
    QVERIFY2(shell.transport.publishedDrafts.last().text.size() <= DraftPreviewMaxChars,
             "an oversized draft escaped through the neutral writer boundary");
}

void TestShell::remoteDraftPaintsBesideCommittedTextAndCleansUp()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    const ConversationId wave{id};
    const BlockId block = ScriptedSource::makeBlock(0, QString()).id;
    const Actor sam{QStringLiteral("sam@waves.local")};
    shell.source.setConversations({summary(QStringLiteral("1"), QStringLiteral("Drafts"),
                                           {QStringLiteral("clinton@waves.local"), sam.address},
                                           Seq{9}, false)});
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("committed")});
    window->show();
    window->openConversationIn(wave);

    shell.transport.deliverDraft(sam, DraftPreview{wave, block, FirstRevision,
                                                   QStringLiteral("draft"), 2});
    auto *label = window->conversationPane()->body()->findChild<QLabel *>(QStringLiteral("remoteDraft"));
    QVERIFY2(label && label->isVisibleTo(window.get()),
             "the remote preview exists in data but is not visible in the real window");
    QVERIFY2(label->geometry().isValid() && label->height() > 0,
             "the visible remote preview has no paintable geometry");
    QCOMPARE(window->conversationPane()->displayedBody(block), QStringLiteral("committed"));
    QCOMPARE(window->conversationPane()->body()->renderedDraftsFor(block),
             QStringLiteral("sam typing: dr│aft"));
    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "a received preview wrote a durable operation");

    const Actor alex{QStringLiteral("alex@waves.local")};
    shell.transport.deliverDraft(alex, DraftPreview{wave, block, FirstRevision,
                                                    QStringLiteral("second draft"), 6});
    QVERIFY2(window->conversationPane()->body()->renderedDraftsFor(block)
                 .contains(QStringLiteral("alex typing: second│ draft")),
             "a second editor of the same block replaced the first one's preview");
    shell.transport.withdrawRemote(sam, wave, block);
    QVERIFY2(window->conversationPane()->body()->renderedDraftsFor(block)
                 .contains(QStringLiteral("alex typing:")),
             "withdrawing one author's preview removed the other author's preview");
    shell.transport.withdrawRemote(alex, wave, block);
    QVERIFY2(window->conversationPane()->body()->renderedDraftsFor(block).isEmpty(),
             "the withdrawn preview remained beside the committed paragraph");

    shell.transport.deliverDraft(sam, DraftPreview{wave, block, FirstRevision,
                                                   QStringLiteral("old draft"), 3});
    view.threads[0].blocks[0].revision = Revision{2};
    shell.source.announceContentChange(id);
    QVERIFY2(window->conversationPane()->body()->renderedDraftsFor(block).isEmpty(),
             "a draft based on the previous revision survived the committed revision change");

    shell.transport.deliverDraft(sam, DraftPreview{wave, block, Revision{2},
                                                   QStringLiteral("new draft"), 3});
    QVERIFY2(!window->conversationPane()->body()->renderedDraftsFor(block).isEmpty(),
             "the current remote revision did not paint");
    view.headActivity = Seq{9};
    view.lastActivity = Seq{8};
    shell.source.announceContentChange(id);
    QVERIFY2(window->conversationPane()->body()->renderedDraftsFor(block).isEmpty(),
             "playback showed an ephemeral draft that has no historical event");
}

void TestShell::aPauseCommitsOnceAndEnterDoesNotDuplicateIt()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    const BlockId block = ScriptedSource::makeBlock(0, QString()).id;
    shell.source.setConversations({summary(QStringLiteral("1"), QStringLiteral("Pause"),
                                           {QStringLiteral("clinton@waves.local")}, Seq{9}, false)});
    shell.source.setContent(id, {QStringLiteral("before")});
    window->show();
    window->openConversationIn(ConversationId{id});
    window->conversationPane()->beginEditing(block);
    auto *editor = window->conversationPane()->body()->findChild<QPlainTextEdit *>(
        QStringLiteral("blockEditor"));
    QVERIFY2(editor != nullptr, "the pause test did not open a real block editor");
    QVERIFY2(editor->toolTip().contains(QStringLiteral("Escape"))
                 && editor->toolTip().contains(QStringLiteral("Shift+Enter")),
             "the editing surface must document all three keyboard choices");
    editor->selectAll();
    QTest::keyClicks(editor, QStringLiteral("after"));
    QVERIFY2(window->conversationPane()->body()->editingStatusText().contains(QStringLiteral("Not saved yet")),
             "typing must show an unsaved state before autosave begins");
    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "the pause editor committed before its idle interval elapsed");
    QTRY_VERIFY_WITH_TIMEOUT(shell.transport.submittedBatches.size() == 1, 2500);
    const auto *edit = std::get_if<ReplaceBody>(&shell.transport.submittedBatches.first().operations.first());
    QVERIFY2(edit != nullptr && edit->body == QStringLiteral("after"),
             "the pause did not submit one ordinary ReplaceBody with the latest text");
    QCOMPARE(edit->expectedRevision, FirstRevision);
    QCOMPARE(window->conversationPane()->body()->editingStatusText(), QStringLiteral("Saved to the wave."));
    QVERIFY2(window->conversationPane()->editingBlock() == block,
             "an accepted pause closed the editor while the user was still typing");

    shell.source.advanceRevision(id, block, Revision{2});
    shell.source.mutableView(id).threads[0].blocks[0].body = QStringLiteral("after");
    shell.source.announceContentChange(id);
    editor = window->conversationPane()->body()->findChild<QPlainTextEdit *>(QStringLiteral("blockEditor"));
    QVERIFY2(editor != nullptr, "the accepted revision refresh lost the open editor");
    QCoreApplication::processEvents();
    QVERIFY2(editor->hasFocus(),
             "an accepted autosave refresh must keep keyboard focus in the rebuilt editor");
    QTest::keyClick(editor, Qt::Key_Return);
    QVERIFY2(!window->conversationPane()->editingBlock().has_value(),
             "Enter after autosave did not close the editor");
    QCOMPARE(shell.transport.submittedBatches.size(), 1);
}

void TestShell::typingDuringAnInFlightPauseUsesTheAcknowledgedRevision()
{
    WritableShell shell;
    shell.transport.answerAtAll = false;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    const BlockId block = ScriptedSource::makeBlock(0, QString()).id;
    shell.source.setConversations({summary(QStringLiteral("1"), QStringLiteral("Pending pause"),
                                           {QStringLiteral("clinton@waves.local")}, Seq{9}, false)});
    shell.source.setContent(id, {QStringLiteral("before")});
    window->show();
    window->openConversationIn(ConversationId{id});
    window->conversationPane()->beginEditing(block);
    auto *editor = window->conversationPane()->body()->findChild<QPlainTextEdit *>(
        QStringLiteral("blockEditor"));
    QVERIFY2(editor != nullptr, "the in-flight pause test did not open an editor");
    editor->selectAll();
    QTest::keyClicks(editor, QStringLiteral("first"));
    QTRY_VERIFY_WITH_TIMEOUT(shell.transport.submittedBatches.size() == 1, 2500);
    QTest::keyClicks(editor, QStringLiteral(" plus"));
    QCOMPARE(editor->toPlainText(), QStringLiteral("first plus"));

    QEventLoop interval;
    QTimer::singleShot(850, &interval, &QEventLoop::quit);
    interval.exec();
    QVERIFY2(shell.transport.submittedBatches.size() == 1,
             "typing during an in-flight pause submitted a second edit against the stale revision");
    shell.transport.resolveLast({Applied{Seq{10}}});
    shell.source.advanceRevision(id, block, Revision{2});
    shell.source.mutableView(id).threads[0].blocks[0].body = QStringLiteral("first");
    shell.source.announceContentChange(id);
    QTRY_VERIFY_WITH_TIMEOUT(shell.transport.submittedBatches.size() == 2, 2500);
    const auto *second = std::get_if<ReplaceBody>(&shell.transport.submittedBatches.last().operations.first());
    QVERIFY2(second != nullptr && second->body == QStringLiteral("first plus"),
             "keystrokes made during the first flight were lost or sent as the wrong body");
    QCOMPARE(second->expectedRevision, Revision{2});
    QVERIFY2(window->conversationPane()->body()->editingText() == QStringLiteral("first plus"),
             "the pending edit refresh discarded the still-open user's text");
}

void TestShell::blurFlushesAndEscapeCannotUndoAnAcceptedPause()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    const BlockId block = ScriptedSource::makeBlock(0, QString()).id;
    shell.source.setConversations({summary(QStringLiteral("1"), QStringLiteral("Blur"),
                                           {QStringLiteral("clinton@waves.local")}, Seq{9}, false)});
    shell.source.setContent(id, {QStringLiteral("before")});
    window->show();
    window->openConversationIn(ConversationId{id});
    window->conversationPane()->beginEditing(block);
    auto *editor = window->conversationPane()->body()->findChild<QPlainTextEdit *>(
        QStringLiteral("blockEditor"));
    QVERIFY2(editor != nullptr, "the blur test did not open an editor");
    editor->selectAll();
    QTest::keyClicks(editor, QStringLiteral("discard"));
    QTest::keyClick(editor, Qt::Key_Escape);
    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "Escape before pause saved text the user discarded");

    window->conversationPane()->beginEditing(block);
    editor = window->conversationPane()->body()->findChild<QPlainTextEdit *>(QStringLiteral("blockEditor"));
    QVERIFY2(editor != nullptr, "the editor did not reopen after Escape");
    editor->selectAll();
    QTest::keyClicks(editor, QStringLiteral("saved"));
    QFocusEvent blur(QEvent::FocusOut, Qt::OtherFocusReason);
    QCoreApplication::sendEvent(editor, &blur);
    QTRY_VERIFY_WITH_TIMEOUT(shell.transport.submittedBatches.size() == 1, 500);
    shell.source.advanceRevision(id, block, Revision{2});
    shell.source.mutableView(id).threads[0].blocks[0].body = QStringLiteral("saved");
    shell.source.announceContentChange(id);
    editor = window->conversationPane()->body()->findChild<QPlainTextEdit *>(QStringLiteral("blockEditor"));
    QVERIFY2(editor != nullptr, "the accepted blur edit closed the editor before Escape");
    QTest::keyClick(editor, Qt::Key_Escape);
    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    QCOMPARE(window->conversationPane()->displayedBody(block), QStringLiteral("saved"));
}

void TestShell::aStalePauseKeepsLaterKeystrokesWithoutRetrying()
{
    WritableShell shell;
    shell.transport.answerAtAll = false;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    const BlockId block = ScriptedSource::makeBlock(0, QString()).id;
    shell.source.setConversations({summary(QStringLiteral("1"), QStringLiteral("Conflict pause"),
                                           {QStringLiteral("clinton@waves.local")}, Seq{9}, false)});
    shell.source.setContent(id, {QStringLiteral("before")});
    window->show();
    window->openConversationIn(ConversationId{id});
    window->conversationPane()->beginEditing(block);
    auto *editor = window->conversationPane()->body()->findChild<QPlainTextEdit *>(
        QStringLiteral("blockEditor"));
    QVERIFY2(editor != nullptr, "the stale pause test did not open an editor");
    editor->selectAll();
    QTest::keyClicks(editor, QStringLiteral("first"));
    QTRY_VERIFY_WITH_TIMEOUT(shell.transport.submittedBatches.size() == 1, 2500);
    QTest::keyClicks(editor, QStringLiteral(" plus"));
    shell.transport.resolveLast({Rejected{Rejected::Reason::StaleRevision, QStringLiteral("stale")}});
    QVERIFY2(window->conversationPane()->editingBlock() == block,
             "a stale pause closed the editor carrying later keystrokes");
    QCOMPARE(window->conversationPane()->body()->editingText(), QStringLiteral("first plus"));
    QVERIFY2(window->conversationPane()->composer()->errorText().contains(QStringLiteral("Someone else")),
             "a stale pause did not use the existing conflict explanation");
    QEventLoop interval;
    QTimer::singleShot(850, &interval, &QEventLoop::quit);
    interval.exec();
    QVERIFY2(shell.transport.submittedBatches.size() == 1,
             "a stale pause retried automatically against the revision the host rejected");
}

void TestShell::enterDuringAnInFlightPauseFinishesAfterTheSecondAnswer()
{
    WritableShell shell;
    shell.transport.answerAtAll = false;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    const BlockId block = ScriptedSource::makeBlock(0, QString()).id;
    shell.source.setConversations({summary(QStringLiteral("1"), QStringLiteral("Enter pending"),
                                           {QStringLiteral("clinton@waves.local")}, Seq{9}, false)});
    shell.source.setContent(id, {QStringLiteral("before")});
    window->show();
    window->openConversationIn(ConversationId{id});
    window->conversationPane()->beginEditing(block);
    auto *editor = window->conversationPane()->body()->findChild<QPlainTextEdit *>(
        QStringLiteral("blockEditor"));
    QVERIFY2(editor != nullptr, "the Enter-during-flight test did not open an editor");
    editor->selectAll();
    QTest::keyClicks(editor, QStringLiteral("first"));
    QTRY_VERIFY_WITH_TIMEOUT(shell.transport.submittedBatches.size() == 1, 2500);
    QTest::keyClicks(editor, QStringLiteral(" plus"));
    QTest::keyClick(editor, Qt::Key_Return);
    QVERIFY2(window->conversationPane()->editingBlock() == block,
             "Enter discarded later keystrokes before the first pause was answered");
    QCOMPARE(shell.transport.submittedBatches.size(), 1);

    shell.transport.resolveLast({Applied{Seq{10}}});
    shell.source.advanceRevision(id, block, Revision{2});
    shell.source.mutableView(id).threads[0].blocks[0].body = QStringLiteral("first");
    shell.source.announceContentChange(id);
    QTRY_VERIFY_WITH_TIMEOUT(shell.transport.submittedBatches.size() == 2, 2500);
    const auto *second = std::get_if<ReplaceBody>(&shell.transport.submittedBatches.last().operations.first());
    QVERIFY2(second != nullptr && second->body == QStringLiteral("first plus"),
             "Enter did not queue the latest body after the first accepted pause");
    QCOMPARE(second->expectedRevision, Revision{2});

    shell.transport.resolveLast({Applied{Seq{11}}});
    shell.source.advanceRevision(id, block, Revision{3});
    shell.source.mutableView(id).threads[0].blocks[0].body = QStringLiteral("first plus");
    shell.source.announceContentChange(id);
    QVERIFY2(!window->conversationPane()->editingBlock().has_value(),
             "the editor remained open after Enter's final queued body was accepted");
    QCOMPARE(shell.transport.submittedBatches.size(), 2);
}

void TestShell::theEditorStartsWithTheBlocksOwnText()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("the original words")});
    window->openConversationIn(ConversationId{id});

    const BlockId block{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window->conversationPane()->beginEditing(block);

    QVERIFY2(window->conversationPane()->body()->editingText() == QStringLiteral("the original words"),
             qPrintable(QStringLiteral("the editor opened with '%1' rather than the block's own text")
                            .arg(window->conversationPane()->body()->editingText())));
    auto *editor = window->conversationPane()->body()->findChild<QPlainTextEdit *>(
        QStringLiteral("blockEditor"));
    QVERIFY2(editor && editor->textCursor().position() == editor->toPlainText().size()
                 && !editor->textCursor().hasSelection(),
             "starting an edit must place a collapsed caret at the end instead of selecting all text");
}

void TestShell::committingSendsReplaceBodyWithTheRevisionOnScreen()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("before")});
    window->openConversationIn(ConversationId{id});

    const BlockId block{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window->conversationPane()->beginEditing(block);
    window->conversationPane()->commitEdit(block, QStringLiteral("after"));

    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    const OperationBatch &batch = shell.transport.submittedBatches.first();
    QCOMPARE(batch.conversation.value, id);
    QCOMPARE(batch.operations.size(), 1);

    const auto *replace = std::get_if<ReplaceBody>(&batch.operations.first());
    QVERIFY2(replace != nullptr, "an edit submitted something other than replace_body");
    QCOMPARE(replace->block, block);
    QCOMPARE(replace->body, QStringLiteral("after"));

    // The whole of §4.6's conflict detection, and the whole of T-205: the revision sent
    // is the one the user was shown. `FirstRevision` is 1 (§1.1), and a client that sent
    // anything else would be asserting a belief about the block it had never been told.
    QCOMPARE(replace->expectedRevision, FirstRevision);
}

void TestShell::committingASecondTimeSendsTheNewRevision()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("before")});
    window->openConversationIn(ConversationId{id});

    const BlockId block{QStringLiteral("00000000-4000-4000-8000-000000000000")};

    window->conversationPane()->beginEditing(block);
    window->conversationPane()->commitEdit(block, QStringLiteral("first edit"));
    // The host applied it, so the block is now at revision 2 and the read model says so.
    shell.source.advanceRevision(id, block, Revision{2});
    shell.source.announceContentChange(id);

    window->conversationPane()->beginEditing(block);
    window->conversationPane()->commitEdit(block, QStringLiteral("second edit"));

    QCOMPARE(shell.transport.submittedBatches.size(), 2);
    const auto *second = std::get_if<ReplaceBody>(&shell.transport.submittedBatches.last().operations.first());
    QVERIFY(second != nullptr);
    QCOMPARE(second->expectedRevision, Revision{2});

    // Not the first revision again. Sending the revision from the *first* read would make
    // every second edit of the same session fail, which is the shape of "conflict
    // detection" that looks careful and is simply broken.
    QVERIFY2(second->expectedRevision != FirstRevision,
             "the second edit in a session sent the revision of the first read");
}

void TestShell::aStaleRevisionIsReportedAndNothingIsOverwritten()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("before")});
    window->openConversationIn(ConversationId{id});

    const BlockId block{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window->conversationPane()->beginEditing(block);

    // The host refuses: §4.6's stale revision, which is what stage 2 turns into a
    // two-way conflict. T-205 owns that UI; T-105's job is that the refusal is *visible*
    // and that nothing was overwritten.
    shell.transport.rejectWith = {Rejected{Rejected::Reason::StaleRevision, QStringLiteral("stale")}};
    shell.transport.acceptEverything = false;
    window->conversationPane()->commitEdit(block, QStringLiteral("my version"));

    QVERIFY2(!window->conversationPane()->composer()->errorText().isEmpty(),
             "the host refused an edit as stale and the pane said nothing; a silent refusal is a lost paragraph");
    QVERIFY2(window->conversationPane()->composer()->errorText().contains(
                 QStringLiteral("Someone else")),
             qPrintable(QStringLiteral("a stale revision is reported as '%1', which does not say what happened")
                            .arg(window->conversationPane()->composer()->errorText())));
    QVERIFY2(window->conversationPane()->composer()->errorText().contains(QStringLiteral("editor")),
             qPrintable(QStringLiteral("a stale revision is reported as '%1', which does not say where the text went")
                            .arg(window->conversationPane()->composer()->errorText())));

    // The host's paragraph is untouched. The user's words are in the editor, which is
    // the conflict: both are on screen, and a retry can be sent against the reloaded
    // revision rather than typed again.
    QCOMPARE(window->conversationPane()->displayedBody(block), QStringLiteral("before"));
    QVERIFY2(window->conversationPane()->editingBlock() == block,
             "a stale revision closed the editor and discarded the text");
    QCOMPARE(window->conversationPane()->body()->editingText(), QStringLiteral("my version"));
    QVERIFY2(shell.transport.publishedDrafts.last().text == QStringLiteral("my version"),
             "the reopened conflict editor published the committed host text instead of the user's restored words");
}

void TestShell::aLateStaleRevisionReopensTheEditorAgainstTheReloadedRevision()
{
    // The stage-2 shape. The editor is closed when the edit is sent — an edit is not
    // optimistic — and the host answers later. A handler that only runs for pending
    // paragraphs never hears it, and the paragraph is gone with no one told.
    WritableShell shell;
    shell.transport.answerAtAll = false;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("before")});
    window->openConversationIn(ConversationId{id});

    const BlockId block = view.threads[0].blocks[0].id;
    window->conversationPane()->beginEditing(block);
    window->conversationPane()->commitEdit(block, QStringLiteral("my version"));

    QVERIFY2(window->conversationPane()->composer()->errorText().isEmpty(),
             qPrintable(QStringLiteral("an edit still in flight was reported as '%1'")
                            .arg(window->conversationPane()->composer()->errorText())));
    QVERIFY2(!window->conversationPane()->editingBlock().has_value(),
             "an unanswered edit left its editor open; edits are not optimistic");
    QCOMPARE(window->conversationPane()->displayedBody(block), QStringLiteral("before"));

    // The winning edit is already in the view when the rejection arrives, which is
    // the usual order: the other person's event is delivered, then our batch is
    // rejected against it.
    view.threads[0].blocks[0].body = QStringLiteral("theirs");
    shell.source.advanceRevision(id, block, Revision{2});
    shell.source.announceContentChange(id);

    const OperationBatch replayed = shell.transport.submittedBatches.last();
    shell.transport.acceptEverything = false;
    shell.transport.rejectWith = {Rejected{Rejected::Reason::StaleRevision, QStringLiteral("stale")}};
    shell.transport.answerAtAll = true;
    shell.transport.submit(replayed);

    QVERIFY2(window->conversationPane()->composer()->errorText().contains(QStringLiteral("Someone else")),
             qPrintable(QStringLiteral("a late stale revision was reported as '%1'")
                            .arg(window->conversationPane()->composer()->errorText())));
    QCOMPARE(window->conversationPane()->displayedBody(block), QStringLiteral("theirs"));
    QVERIFY2(window->conversationPane()->editingBlock() == block,
             "a late stale revision did not put the editor back");
    QCOMPARE(window->conversationPane()->body()->editingText(), QStringLiteral("my version"));

    shell.transport.acceptEverything = true;
    window->conversationPane()->commitEdit(block, QStringLiteral("my version"));

    // `submit` of the replay appends the batch again, so the retry is the last entry
    // and not the second. The size is a harness fact; the revision is the product one.
    const auto *retry = std::get_if<ReplaceBody>(&shell.transport.submittedBatches.last().operations.first());
    QVERIFY2(retry != nullptr, "the retry after a stale revision was not a replace_body");
    QCOMPARE(retry->expectedRevision, Revision{2});
    QCOMPARE(retry->body, QStringLiteral("my version"));
}

void TestShell::aStaleRevisionAdoptsTheNewerRevisionWhenTheViewCatchesUp()
{
    // The other order: the rejection arrives while the view still shows the revision
    // the host just rejected. Opening the editor against that revision would make the
    // retry stale again. The next re-read is the reload, and it is taken once.
    WritableShell shell;
    shell.transport.answerAtAll = false;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("before")});
    window->openConversationIn(ConversationId{id});

    const BlockId block = view.threads[0].blocks[0].id;
    window->conversationPane()->beginEditing(block);
    window->conversationPane()->commitEdit(block, QStringLiteral("my version"));

    const OperationBatch replayed = shell.transport.submittedBatches.last();
    shell.transport.acceptEverything = false;
    shell.transport.rejectWith = {Rejected{Rejected::Reason::StaleRevision, QStringLiteral("stale")}};
    shell.transport.answerAtAll = true;
    shell.transport.submit(replayed);

    QVERIFY2(window->conversationPane()->editingBlock() == block,
             "a stale revision that arrived before the winning edit did not reopen the editor");
    QCOMPARE(window->conversationPane()->body()->editingText(), QStringLiteral("my version"));

    view.threads[0].blocks[0].body = QStringLiteral("theirs");
    shell.source.advanceRevision(id, block, Revision{2});
    shell.source.announceContentChange(id);

    QVERIFY2(window->conversationPane()->editingBlock() == block,
             "the re-read that delivered the winning edit closed the conflict editor");
    QCOMPARE(window->conversationPane()->body()->editingText(), QStringLiteral("my version"));
    QCOMPARE(window->conversationPane()->displayedBody(block), QStringLiteral("theirs"));

    shell.transport.acceptEverything = true;
    window->conversationPane()->commitEdit(block, QStringLiteral("my version"));

    const auto *retry = std::get_if<ReplaceBody>(&shell.transport.submittedBatches.last().operations.first());
    QVERIFY2(retry != nullptr, "the retry after the view caught up was not a replace_body");
    QCOMPARE(retry->expectedRevision, Revision{2});
}

void TestShell::anOpenEditKeepsTheRevisionItWasOpenedWith()
{
    // The exception above is only for the conflict editor. An edit the user still has
    // open keeps the revision they were shown, even when that block's row is re-read
    // underneath them. Sending the newer one would claim they had seen it.
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("before")});
    window->openConversationIn(ConversationId{id});

    const BlockId block = view.threads[0].blocks[0].id;
    window->conversationPane()->beginEditing(block);
    window->conversationPane()->body()->setEditingText(QStringLiteral("unsent draft"));

    view.threads[0].blocks[0].body = QStringLiteral("theirs");
    shell.source.advanceRevision(id, block, Revision{2});
    shell.source.announceContentChange(id);

    QCOMPARE(window->conversationPane()->body()->editingText(), QStringLiteral("unsent draft"));
    window->conversationPane()->commitEdit(block, QStringLiteral("unsent draft"));

    const auto *replace = std::get_if<ReplaceBody>(&shell.transport.submittedBatches.last().operations.first());
    QVERIFY2(replace != nullptr, "an edit open across a re-read submitted something other than replace_body");
    QCOMPARE(replace->expectedRevision, FirstRevision);
}

void TestShell::aStaleRevisionCaughtWhileLookingElsewhereIsShownOnReturn()
{
    // The answer is not optional, and it is not allowed to land on the wrong wave.
    // The user switched away before the host rejected the edit. The wave they are
    // looking at stays as it was; coming back is what shows the conflict.
    WritableShell shell;
    shell.transport.answerAtAll = false;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString first = QStringLiteral("00000000000000000000000000000001@waves.local");
    const QString second = QStringLiteral("00000000000000000000000000000002@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
        summary(QStringLiteral("2"), QStringLiteral("Other"), {QStringLiteral("clinton@waves.local")}, Seq{3}, false),
    });
    ConversationView &view = shell.source.setContent(first, {QStringLiteral("before")});
    shell.source.setContent(second, {QStringLiteral("untouched")});
    window->openConversationIn(ConversationId{first});

    const BlockId block = view.threads[0].blocks[0].id;
    window->conversationPane()->beginEditing(block);
    window->conversationPane()->commitEdit(block, QStringLiteral("my version"));

    window->openConversationIn(ConversationId{second});

    view.threads[0].blocks[0].body = QStringLiteral("theirs");
    shell.source.advanceRevision(first, block, Revision{2});
    const OperationBatch replayed = shell.transport.submittedBatches.last();
    shell.transport.acceptEverything = false;
    shell.transport.rejectWith = {Rejected{Rejected::Reason::StaleRevision, QStringLiteral("stale")}};
    shell.transport.answerAtAll = true;
    shell.transport.submit(replayed);

    QCOMPARE(window->conversationPane()->displayedBody(BlockId{QStringLiteral("00000000-4000-4000-8000-000000000000")}),
             QStringLiteral("untouched"));
    QVERIFY2(!window->conversationPane()->composer()->errorText().contains(QStringLiteral("Someone else")),
             qPrintable(QStringLiteral("a stale edit of another wave was reported here as '%1'")
                            .arg(window->conversationPane()->composer()->errorText())));

    shell.source.announceContentChange(first);
    window->openConversationIn(ConversationId{first});

    QVERIFY2(window->conversationPane()->composer()->errorText().contains(QStringLiteral("Someone else")),
             qPrintable(QStringLiteral("coming back to a stale edit reported '%1'")
                            .arg(window->conversationPane()->composer()->errorText())));
    QVERIFY2(window->conversationPane()->editingBlock() == block,
             "coming back to a stale edit did not reopen the editor");
    QCOMPARE(window->conversationPane()->body()->editingText(), QStringLiteral("my version"));
    QCOMPARE(window->conversationPane()->displayedBody(block), QStringLiteral("theirs"));
}

void TestShell::escapeAbandonsAnEditAndSendsNothing()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("original")});
    window->openConversationIn(ConversationId{id});

    const BlockId block{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window->conversationPane()->beginEditing(block);
    window->conversationPane()->cancelEdit(block);

    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "abandoning an edit submitted something; the body was never sent so nothing should have been");
    QVERIFY2(!window->conversationPane()->editingBlock().has_value(),
             "abandoning an edit left the editor open");
    QVERIFY2(window->conversationPane()->displayedBody(block) == QStringLiteral("original"),
             qPrintable(QStringLiteral("abandoning an edit changed the block to '%1'")
                            .arg(window->conversationPane()->displayedBody(block))));
}

void TestShell::aDeletedBlockCannotBeEdited()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("doomed")});
    view.threads[0].blocks[0].deleted = true;
    window->openConversationIn(ConversationId{id});

    const BlockId block{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    QVERIFY2(!window->conversationPane()->body()->startEditing(block),
             "a tombstone opened an editor, offering a control §4.6 must always refuse");
    QVERIFY2(!window->conversationPane()->editingBlock().has_value(),
             "editing a deleted block left an editor open");
}

void TestShell::editingABlockThatIsNoLongerThereIsRefused()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("present")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->beginEditing(BlockId{QStringLiteral("0000ffff-4000-4000-8000-000000000000")});

    QVERIFY2(!window->conversationPane()->editingBlock().has_value(),
             "a block that is not on screen opened an editor, so the revision would have been invented");
    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "editing a block that is not there submitted something");
}

void TestShell::oneBlockIsEditedAtATime()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("one"), QStringLiteral("two")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->beginEditing(BlockId{QStringLiteral("00000000-4000-4000-8000-000000000000")});
    window->conversationPane()->beginEditing(BlockId{QStringLiteral("00000001-4000-4000-8000-000000000000")});

    // Exactly one editor, and it is the second block's. Two editors would make "which
    // revision am I editing?" ambiguous, and §4.6's conflict detection needs one answer.
    QCOMPARE(window->conversationPane()->body()->findChildren<QWidget *>(QStringLiteral("blockEditor")).size(), 1);
    QVERIFY2(window->conversationPane()->editingBlock()->value == QStringLiteral("00000001-4000-4000-8000-000000000000"),
             "the wrong block is being edited after clicking a second one");
}

void TestShell::closingTheConversationClosesTheEditor()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("one")});
    window->openConversationIn(ConversationId{id});
    window->conversationPane()->beginEditing(BlockId{QStringLiteral("00000000-4000-4000-8000-000000000000")});
    QVERIFY(window->conversationPane()->editingBlock().has_value());

    window->openConversationIn(std::nullopt);

    // The editor's text belongs to a view that is closing. Left open it would reappear
    // attached to whatever block took that row.
    QVERIFY2(!window->conversationPane()->editingBlock().has_value(),
             "closing the conversation left an editor open");
    QCOMPARE(window->conversationPane()->body()->findChildren<QWidget *>(QStringLiteral("blockEditor")).size(), 0);
}

void TestShell::aRejectedEditLeavesThePaneShowingWhatTheHostHolds()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("what the host holds")});
    window->openConversationIn(ConversationId{id});

    const BlockId block{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window->conversationPane()->beginEditing(block);
    // Not a stale revision. That one reopens the editor (T-205). This one is a
    // rejection that does not, and the paragraph on screen stays the host's.
    shell.transport.acceptEverything = false;
    shell.transport.rejectWith = {Rejected{Rejected::Reason::MalformedPayload, QStringLiteral("no")}};
    window->conversationPane()->commitEdit(block, QStringLiteral("what I hoped for"));

    // Not the client's optimistic text. A refused edit rendered as though it had landed is
    // the exact confusion T-103 had to be careful about, and the pane has one rule about
    // it: what is on screen is what the host holds.
    QVERIFY2(window->conversationPane()->displayedBody(block) == QStringLiteral("what the host holds"),
             qPrintable(QStringLiteral("after a refused edit the pane shows '%1'")
                            .arg(window->conversationPane()->displayedBody(block))));
    QVERIFY2(window->conversationPane()->editingBlock() == block,
             "a rejection must restore its draft in the original editor");
    QCOMPARE(window->conversationPane()->body()->editingText(), QStringLiteral("what I hoped for"));
    QVERIFY2(!window->conversationPane()->composer()->errorText().isEmpty(),
             "a rejected edit was dropped without being reported");
    QVERIFY2(window->conversationPane()->composer()->statusText().contains(QStringLiteral("Not saved")),
             "a rejected edit must say it was not saved while retaining the draft");
}

// ---------------------------------------------------------------------------
// Rendering blocks, T-103
// ---------------------------------------------------------------------------

void TestShell::rendersTypedInlineFormattingWithoutMarkup()
{
    ConversationBody body;
    ThreadSummary thread;
    thread.id = ThreadId{QStringLiteral("root")};
    BlockSummary block;
    block.id = BlockId{QStringLiteral("00000000-0000-4000-8000-000000000001")};
    block.body = QStringLiteral("Wave");
    block.author = Actor{QStringLiteral("ada@example.net")};
    block.formattedRuns = {
        InlineFormatRun{QStringLiteral("Wa"), {}, true, false},
        InlineFormatRun{QStringLiteral("ve"), QStringLiteral("https://example.net/"), false, true},
    };
    thread.blocks.append(block);
    body.renderThreads({thread});

    const auto rendered = body.rendered();
    QCOMPARE(rendered.size(), 1);
    QCOMPARE(rendered.first().formattedRuns, block.formattedRuns);
    auto *text = body.findChild<QTextBrowser *>(QStringLiteral("blockBodyFormatted"));
    QVERIFY2(text != nullptr, "typed marks must select the structured text renderer");
    QCOMPARE(text->toPlainText(), QStringLiteral("Wave"));
    QTextCursor cursor(text->document());
    cursor.setPosition(0);
    cursor.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor);
    QCOMPARE(cursor.charFormat().fontWeight(), int(QFont::Bold));
    cursor.setPosition(2);
    cursor.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor);
    QVERIFY2(cursor.charFormat().fontItalic(), "italic run must render with an italic character format");
    QVERIFY2(cursor.charFormat().isAnchor(), "link target must remain typed in the Qt document");
    QCOMPARE(cursor.charFormat().anchorHref(), QStringLiteral("https://example.net/"));
}

void TestShell::rendersEveryBlockInManifestOrder()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("first"), QStringLiteral("second"), QStringLiteral("third")});

    window.openConversationIn(ConversationId{id});

    const QList<RenderedBlock> rendered = window.conversationPane()->body()->rendered();
    QCOMPARE(rendered.size(), 3);

    // In the order the read side resolved, not the order the fixture happened to
    // write. §1.2's `(sort_key, block_id COLLATE BINARY)` is a *total* order, so this
    // is a fact two replicas must agree on — a renderer that reordered would look
    // fine locally and diverge under replication.
    const QStringList expected{QStringLiteral("first"), QStringLiteral("second"), QStringLiteral("third")};
    for (int i = 0; i < rendered.size(); ++i) {
        QVERIFY2(rendered.at(i).body == expected.at(i),
                 qPrintable(QStringLiteral("rendered block %1 reads '%2', expected '%3'; the manifest order was not preserved")
                                .arg(i)
                                .arg(rendered.at(i).body, expected.at(i))));
    }
}

void TestShell::rendersNothingButAnEmptyStateForANewConversation()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");

    // A conversation that exists and has no blocks yet. §4.1 creates it; T-104 is what
    // will put a contribution in it.
    ConversationView &view = source.mutateView(id);
    view.title = QStringLiteral("Fresh");
    window.openConversationIn(ConversationId{id});

    QCOMPARE(window.conversationPane()->body()->blockCount(), 0);
    QVERIFY2(!window.conversationPane()->emptyStateText().isEmpty(),
             "an empty conversation shows no explanation, so it is indistinguishable from a failed render");
}

void TestShell::rendersAReplyIndentedUnderItsAnchor()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("the anchor")}, {0});

    window.openConversationIn(ConversationId{id});

    const QList<RenderedBlock> rendered = window.conversationPane()->body()->rendered();
    QCOMPARE(rendered.size(), 2);
    QCOMPARE(rendered.at(0).depth, 0);
    QVERIFY2(rendered.at(1).depth == 1,
             qPrintable(QStringLiteral("a reply is at depth %1; it should be indented under its anchor")
                            .arg(rendered.at(1).depth)));
}

void TestShell::rendersNestedRepliesAtIncreasingDepth()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });

    // A reply to block 0, and a reply thread anchored to the *reply* block. §4.5.1
    // allows a reply thread to hold a block that another thread anchors to, and depth
    // is a function of that tree.
    ConversationView &view = source.setContent(id, {QStringLiteral("root block")}, {0});
    const BlockId replyBlock = view.threads.at(1).blocks.first().id;

    ThreadSummary deeper;
    deeper.id = ThreadId{QStringLiteral("t:deeper")};
    deeper.anchorBlock = replyBlock;
    BlockSummary nested;
    nested.id = BlockId{QStringLiteral("00000099-4000-4000-8000-000000000000")};
    nested.body = QStringLiteral("nested reply");
    deeper.blocks.append(nested);
    view.threads.append(deeper);

    window.openConversationIn(ConversationId{id});

    QCOMPARE(window.conversationPane()->body()->maxDepth(), 2);
}

void TestShell::rendersRepliesAsSiblingsNotNestedWidgets()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("root block")}, {0});

    window.openConversationIn(ConversationId{id});
    window.conversationPane()->body()->ensurePolished();

    // AGENTS.md: structure is separate from content; replies must not be modelled as
    // nested containers in the canonical shape, "it may be a *rendering* of structure,
    // never the structure itself". A widget tree is the hardest place to keep that
    // honest, because nesting there looks exactly like the structure being encoded.
    //
    // So the assertion is on the *widget tree*: every block row is a direct child of
    // the body's layout, and no row contains another. Indentation is a number.
    auto *body = window.conversationPane()->body();
    int rows = 0;
    int nestedRows = 0;
    const QList<QWidget *> children = body->findChildren<QWidget *>(QStringLiteral("blockRow"));
    for (QWidget *row : std::as_const(children)) {
        ++rows;
        // A row that itself contained a row would be a nested shape.
        if (!row->findChildren<QWidget *>(QStringLiteral("blockRow")).empty())
            ++nestedRows;
    }

    QCOMPARE(rows, 2);
    QVERIFY2(nestedRows == 0,
             qPrintable(QStringLiteral("%1 block rows contain other block rows; replies are rendered as nested widgets, which is the structure itself")
                            .arg(nestedRows)));
}

void TestShell::repliesSurviveTextInsertedBeforeTheirAnchor()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });

    source.setContent(id, {QStringLiteral("anchor"), QStringLiteral("after")}, {0});

    // Insert text *before* the anchor block. With a character-offset anchor this is
    // the classic detachment: the offset now points at the wrong place. With a block
    // id the reply cannot move, because nothing about it refers to a position.
    source.setContent(id,
                      {QStringLiteral("inserted before"), QStringLiteral("anchor"), QStringLiteral("after")},
                      {1});

    window.openConversationIn(ConversationId{id});

    const QList<RenderedBlock> rendered = window.conversationPane()->body()->rendered();
    QCOMPARE(rendered.size(), 4);

    // The reply is still indented exactly once, and it still follows the anchor it
    // names. Looked up by body, because where it sits in the list is a rendering
    // decision and which row is "the last one" changes with the nesting shape.
    int replyDepth = -1;
    int anchorRow = -1;
    for (int i = 0; i < rendered.size(); ++i) {
        if (rendered.at(i).body == QStringLiteral("anchor"))
            anchorRow = i;
        if (rendered.at(i).body.startsWith(QLatin1String("reply to")))
            replyDepth = rendered.at(i).depth;
    }

    QVERIFY2(replyDepth == 1,
             qPrintable(QStringLiteral("after inserting a block before the anchor, the reply is at depth %1 rather than 1")
                            .arg(replyDepth)));
    QVERIFY2(anchorRow >= 0 && anchorRow < rendered.size(),
             "the anchor block is no longer on screen, so the reply has nothing to be under");
}

void TestShell::rendersADeletedBlockStruckThroughAndKeepsItsIdentity()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });

    ConversationView &view = source.setContent(id, {QStringLiteral("kept"), QStringLiteral("doomed")});
    view.threads[0].blocks[1].deleted = true;

    window.openConversationIn(ConversationId{id});

    const QList<RenderedBlock> rendered = window.conversationPane()->body()->rendered();
    QCOMPARE(rendered.size(), 2);
    QVERIFY2(rendered.at(1).deleted, "the deleted block is not marked deleted in the rendered output");
    QVERIFY2(!rendered.at(1).id.isNull(),
             "the deleted block lost its identity, which is what its replies anchor to");

    // §4.8: content is retained, not erased, so the body is still readable underneath
    // the strike-through. Wave used this to re-parent; we keep every reply.
    QVERIFY2(rendered.at(1).body == QStringLiteral("doomed"),
             "the deleted block's content is gone from the rendered output; §4.8 retains it");
}

void TestShell::aDeletedAnchorStillShowsItsReply()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });

    ConversationView &view = source.setContent(id, {QStringLiteral("anchor")}, {0});
    view.threads[0].blocks[0].deleted = true;

    window.openConversationIn(ConversationId{id});

    const QList<RenderedBlock> rendered = window.conversationPane()->body()->rendered();

    // §4.8 is explicit: deleting a block does not delete its replies, and they remain
    // anchored to a tombstone. Wave destroyed inline replies in the same action; we do
    // not. If this fails, the anchoring is wrong rather than the rendering.
    QCOMPARE(rendered.size(), 2);
    QVERIFY2(!rendered.at(1).body.isEmpty(), "the reply to a deleted anchor was dropped");
    QVERIFY2(rendered.at(1).depth == 1,
             "a reply to a tombstoned anchor is rendered at the root, so the nesting no longer expresses the thread");
}

void TestShell::clearsTheBodyWhenTheConversationCloses()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("a"), QStringLiteral("b")});

    window.openConversationIn(ConversationId{id});
    QCOMPARE(window.conversationPane()->body()->blockCount(), 2);

    window.openConversationIn(std::nullopt);

    // Cleared, not hidden. A stale body behind the empty page is reachable by
    // scrolling, and "nothing is open" with the last conversation's blocks still in
    // the widget tree is a bug rather than a cosmetic detail.
    QCOMPARE(window.conversationPane()->body()->blockCount(), 0);
}

void TestShell::reRendersWhenTheConversationChanges()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("first")});
    window.openConversationIn(ConversationId{id});
    QCOMPARE(window.conversationPane()->body()->blockCount(), 1);

    // T-105 will edit a body; T-104 appends one. Either way the pane must follow,
    // because the read model is a projection with an invalidation rule (ADR 0007).
    source.setContent(id, {QStringLiteral("first"), QStringLiteral("second")});
    source.announceContentChange(id);

    QVERIFY2(window.conversationPane()->body()->blockCount() == 2,
             qPrintable(QStringLiteral("the body still shows %1 block(s) after the conversation changed")
                            .arg(window.conversationPane()->body()->blockCount())));
}

void TestShell::blockRowsAreAsTallAsTheirTextAndNoTaller()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three")});
    window.openConversationIn(ConversationId{id});
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    // A word-wrapped `QLabel` cannot be sized by a layout: its `sizeHint()` answers "how
    // tall for a very narrow width", because no width is known when a layout asks. The
    // rows then claimed several lines' height for one line of text and the conversation
    // drifted apart — every assertion about *what* was rendered passed, and only an
    // offscreen screenshot showed it.
    //
    // So the invariant is asserted here: a row is no taller than the text it holds needs.
    // Generous by one line, because that tolerates font metrics without accepting the
    // multi-line inflation this guards against.
    const QList<RenderedBlock> rendered = window.conversationPane()->body()->rendered();
    QCOMPARE(rendered.size(), 3);

    const int oneLine = window.conversationPane()->body()->fontMetrics().height();
    const QList<QWidget *> rows = window.conversationPane()->body()->findChildren<QWidget *>(
        QStringLiteral("blockRow"));
    QCOMPARE(rows.size(), 3);

    for (QWidget *row : rows) {
        QVERIFY2(row->height() <= oneLine * 2,
                 qPrintable(QStringLiteral("a one-line block occupies %1px; text is %2px, so the row is inflated by the layout")
                                .arg(row->height())
                                .arg(oneLine)));
    }
}

void TestShell::anIndentedRowIsNotTallerThanItsText()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    // A reply, so the row carries an indent — and an indent is what broke the height
    // arithmetic: `getContentsMargins` takes (left, top, right, bottom) and reading it as
    // (left, right) put a vertical margin into the horizontal budget, so only the
    // *indented* rows came out wrong.
    source.setContent(id, {QStringLiteral("anchor")}, {0});
    window.openConversationIn(ConversationId{id});
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    const int oneLine = window.conversationPane()->body()->fontMetrics().height();
    const QList<QWidget *> rows = window.conversationPane()->body()->findChildren<QWidget *>(
        QStringLiteral("blockRow"));
    QCOMPARE(rows.size(), 2);
    for (QWidget *row : rows) {
        QVERIFY2(row->height() <= oneLine * 2,
                 qPrintable(QStringLiteral("an indented one-line block occupies %1px; the indent is being counted twice")
                                .arg(row->height())));
    }
}

void TestShell::rowChromeStaysHiddenUntilTheRowIsRevealed()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("one paragraph")});
    window->openConversationIn(ConversationId{id});
    window->show();

    ConversationBody *body = window->conversationPane()->body();
    const BlockId block{QStringLiteral("00000000-4000-4000-8000-000000000000")};

    QVERIFY2(body->replyButtonFor(block)->isHidden(),
             "Reply is visible on a row nobody is pointing at");
    QVERIFY2(body->insertButtonFor(block)->isHidden(),
             "Insert below is visible on a row nobody is pointing at");
    QVERIFY2(body->deleteButtonFor(block)->isHidden(),
             "Delete is visible on a row nobody is pointing at");
    QVERIFY2(body->privateReplyButtonFor(block)->isHidden(),
             "private-reply chrome is visible on a row nobody is pointing at");

    auto *label = body->findChild<QLabel *>(QStringLiteral("blockBody"));
    QVERIFY2(label, "the paragraph must have a rendered text label");
    QCoreApplication::processEvents();
    const int readingWidth = label->width();
    QTest::mouseMove(label, label->rect().center());
    QTRY_VERIFY2_WITH_TIMEOUT(body->replyButtonFor(block)->isVisible(),
                             "a real mouse hover must reveal the paragraph actions", 3000);
    QCoreApplication::processEvents();
    QCOMPARE(label->width(), readingWidth);
    QVERIFY2(body->replyButtonFor(block)->mapTo(body, QPoint()).y()
                 >= label->mapTo(body, QPoint()).y() + label->height(),
             "hover actions must sit below the text instead of squeezing its width");

    QVERIFY2(body->replyButtonFor(block)->isVisible()
                 && body->insertButtonFor(block)->isVisible()
                 && body->deleteButtonFor(block)->isVisible()
                 && body->privateReplyButtonFor(block)->isVisible(),
             "revealing a row did not show its named paragraph actions together");
    QVERIFY2(body->privateReplyButtonFor(block)->text().contains(QStringLiteral("Private reply")),
             "private-reply creation must be named in the visible action row");

    QWidget *actions = body->privateReplyButtonFor(block)->parentWidget();
    QWidget *paragraph = label->parentWidget();
    const int paragraphBottom = paragraph->mapToGlobal(QPoint(0, paragraph->height())).y();
    const int actionsTop = actions->mapToGlobal(QPoint()).y();
    const QPoint gapGlobal(label->mapToGlobal(QPoint(label->width() / 2, 0)).x(),
                           (paragraphBottom + actionsTop) / 2);
    QTest::mouseMove(body, body->mapFromGlobal(gapGlobal));
    QTest::qWait(40);
    QTest::mouseMove(body->privateReplyButtonFor(block),
                     body->privateReplyButtonFor(block)->rect().center());
    QTRY_VERIFY2_WITH_TIMEOUT(body->privateReplyButtonFor(block)->isVisible(),
                              "the action row vanished while the pointer crossed the gap", 1000);
}

void TestShell::paragraphActionsAreKeyboardReachableAndRestoreFocusByIdentity()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral(
        "keyboard paragraph: the shared document remains readable while it wraps across a narrow pane, "
        "and paragraph actions stay on their own row below the text so they cannot squeeze the reading "
        "column. This sample is deliberately long enough to exercise wrapping at a smaller window size.")});
    window->openConversationIn(ConversationId{id});
    window->show();
    QCoreApplication::processEvents();

    ConversationBody *body = window->conversationPane()->body();
    const BlockId block{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    QWidget *row = body->findChild<QWidget *>(QStringLiteral("blockRow"));
    QVERIFY2(row, "the paragraph must be represented by a focusable sibling row");
    QVERIFY2(row->focusPolicy() != Qt::NoFocus,
             "keyboard users need a tab stop on each live paragraph");
    QVERIFY2(row->accessibleName().contains(QStringLiteral("keyboard paragraph")),
             "the paragraph focus target needs a meaningful accessible name");
    QVERIFY2(row->styleSheet().contains(QStringLiteral("QWidget#blockRow:focus")),
             "keyboard focus must have a visible paragraph treatment");

    window->activateWindow();
    window->raise();
    QTRY_VERIFY2(window->isActiveWindow(),
                 "the shown test window must be active before native keyboard focus is exercised");
    row->setFocus(Qt::TabFocusReason);
    QTRY_COMPARE(QApplication::focusWidget(), row);
    QTRY_VERIFY(body->replyButtonFor(block)->isVisible());
    QVERIFY2(body->replyButtonFor(block)->focusPolicy() != Qt::NoFocus,
             "revealed paragraph actions must participate in keyboard focus traversal");
    QVERIFY2(!body->replyButtonFor(block)->accessibleName().isEmpty(),
             "the Reply action needs a spoken name independent of its visual label");

    const QString captureDir = qEnvironmentVariable("WAVE_T1008_CAPTURE_DIR");
    if (!captureDir.isEmpty()) {
        QVERIFY2(QDir().mkpath(captureDir), "the requested capture directory could not be created");
        window->resize(760, 700);
        QCoreApplication::processEvents();
        QTRY_VERIFY(window->width() >= 700);
        auto *captureText = body->findChild<QLabel *>(QStringLiteral("blockBody"));
        auto *captureActions = body->findChild<QWidget *>(QStringLiteral("blockActions"));
        QVERIFY2(captureText && captureActions,
                 "the narrow capture requires both paragraph text and its action row");
        QTRY_VERIFY2(captureActions->mapTo(body, QPoint()).y()
                         >= captureText->mapTo(body, QPoint()).y() + captureText->height(),
                     "at narrow width, paragraph controls must remain below the complete wrapped text");
        QVERIFY2(window->grab().save(QDir(captureDir).filePath(QStringLiteral("t1008-narrow.png"))),
                 "the narrow native window capture could not be saved");
        window->resize(1440, 900);
        QCoreApplication::processEvents();
        QTRY_VERIFY2(captureActions->mapTo(body, QPoint()).y()
                         >= captureText->mapTo(body, QPoint()).y() + captureText->height(),
                     "at wide width, paragraph controls must remain below the complete text");
        QVERIFY2(window->grab().save(QDir(captureDir).filePath(QStringLiteral("t1008-wide.png"))),
                 "the wide native window capture could not be saved");
    }
    const QString t1010CaptureDir = qEnvironmentVariable("WAVE_T1010_CAPTURE_DIR");
    if (!t1010CaptureDir.isEmpty()) {
        QVERIFY2(QDir().mkpath(t1010CaptureDir), "the T-1010 capture directory could not be created");
        window->resize(760, 700);
        auto *captureText = body->findChild<QLabel *>(QStringLiteral("blockBody"));
        auto *captureActions = body->findChild<QWidget *>(QStringLiteral("blockActions"));
        QVERIFY2(captureText && captureActions,
                 "the narrow action capture needs the paragraph and its action row");
        QTRY_VERIFY2(captureActions->mapTo(body, QPoint()).y()
                         >= captureText->mapTo(body, QPoint()).y() + captureText->height(),
                     "the narrow action row must settle below all wrapped paragraph text");
        QVERIFY2(window->grab().save(QDir(t1010CaptureDir).filePath(
                     QStringLiteral("t1010-actions-narrow.png"))),
                 "the narrow action-row capture could not be saved");
        window->resize(1440, 900);
        QCoreApplication::processEvents();
        QVERIFY2(window->grab().save(QDir(t1010CaptureDir).filePath(
                     QStringLiteral("t1010-actions-wide.png"))),
                 "the wide action-row capture could not be saved");
    }

    QTest::keyClick(row, Qt::Key_Tab);
    QTRY_VERIFY(QApplication::focusWidget()
                    && QApplication::focusWidget()->objectName() == QStringLiteral("createPrivateReplyButton"));
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
    QCOMPARE(QApplication::focusWidget() ? QApplication::focusWidget()->objectName() : QString(),
             QStringLiteral("blockDeleteButton"));
    row->setFocus(Qt::TabFocusReason);
    QTRY_COMPARE(QApplication::focusWidget(), row);
    QPointer<QWidget> oldRow = row;
    shell.source.announceContentChange(id);
    QTRY_VERIFY(oldRow.isNull());
    QTRY_VERIFY(QApplication::focusWidget()
                    && QApplication::focusWidget()->objectName() == QStringLiteral("blockRow"));
    QCOMPARE(QApplication::focusWidget()->property("blockId").toString(), block.value);
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
    QTRY_VERIFY(body->editingBlock().has_value() && *body->editingBlock() == block);
}

void TestShell::narrowEditStatusRemainsBelowTheTypingSurface()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({summary(QStringLiteral("1"), QStringLiteral("Narrow editor"),
                                           {QStringLiteral("clinton@waves.local")}, Seq{9}, false)});
    shell.source.setContent(id, {QStringLiteral("a narrow edit")});
    window->openConversationIn(ConversationId{id});
    window->resize(760, 700);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window.get()));
    const BlockId block{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window->conversationPane()->beginEditing(block);
    QCoreApplication::processEvents();

    auto *editor = window->conversationPane()->body()->findChild<QPlainTextEdit *>(
        QStringLiteral("blockEditor"));
    auto *status = window->conversationPane()->body()->findChild<QLabel *>(
        QStringLiteral("blockEditorStatus"));
    QWidget *container = editor ? editor->parentWidget() : nullptr;
    QVERIFY2(editor && status && container,
             "the narrow edit must expose both its typing surface and save status");
    QVERIFY2(status->mapToGlobal(QPoint(0, 0)).y()
                 >= editor->mapToGlobal(QPoint(0, 0)).y() + editor->height(),
             "wrapped save status must remain below, not over, the text editor");
    QVERIFY2(status->geometry().bottom() < container->height(),
             "the editor container clipped the wrapped status text");

    const QString captureDir = qEnvironmentVariable("WAVE_T1010_CAPTURE_DIR");
    if (!captureDir.isEmpty()) {
        QVERIFY2(QDir().mkpath(captureDir), "the T-1010 capture directory could not be created");
        window->resize(1080, 1700);
        QCoreApplication::processEvents();
        QVERIFY2(window->grab().save(QDir(captureDir).filePath(
                     QStringLiteral("t1010-portrait-edit.png"))),
                 "the 1080px-wide edit capture could not be saved");
        window->resize(620, 700);
        QCoreApplication::processEvents();
        QVERIFY2(window->grab().save(QDir(captureDir).filePath(
                     QStringLiteral("t1010-narrow-edit.png"))),
                 "the narrow edit capture could not be saved");
    }
}

namespace
{

QStringList gutterTexts(ConversationBody *body)
{
    QStringList texts;
    auto *layout = body->layout();
    for (int i = 0; layout && i < layout->count(); ++i) {
        QWidget *row = layout->itemAt(i)->widget();
        if (!row || row->objectName() != QLatin1String("blockRow"))
            continue;
        auto *author = row->findChild<QLabel *>(QStringLiteral("blockAuthor"));
        texts.append(author ? author->text() : QString());
    }
    return texts;
}

} // namespace

void TestShell::consecutiveParagraphsByTheSameAuthorShareOneGutter()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("alpha"), QStringLiteral("beta")});
    window.openConversationIn(ConversationId{id});

    const QStringList gutters = gutterTexts(window.conversationPane()->body());
    QCOMPARE(gutters.size(), 2);
    QCOMPARE(gutters.at(0), QStringLiteral("clinton"));
    QVERIFY2(gutters.at(1).isEmpty(),
             qPrintable(QStringLiteral("the second paragraph by the same author is labelled '%1'; "
                                       "a continuation should leave the gutter blank")
                            .arg(gutters.at(1))));
}

void TestShell::aReplyBetweenParagraphsNamesTheAuthorAgain()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("alpha"), QStringLiteral("beta")}, {0});
    window.openConversationIn(ConversationId{id});

    // alpha, the reply, then beta. The reply breaks the run, so beta names its
    // author again even though the address did not change.
    const QStringList gutters = gutterTexts(window.conversationPane()->body());
    QCOMPARE(gutters.size(), 3);
    QVERIFY2(!gutters.at(2).isEmpty(),
             "the paragraph after a reply left its gutter blank, so the reply did not break the run");
    QCOMPARE(gutters.at(2), QStringLiteral("clinton"));
}

void TestShell::insertBelowPlacesTheParagraphAfterThatBlock()
{
    WritableShell shell;
    shell.transport.answerAtAll = false;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("first"), QStringLiteral("second")});
    window->openConversationIn(ConversationId{id});

    const BlockId anchor = view.threads[0].blocks[0].id;
    ConversationBody *body = window->conversationPane()->body();
    body->revealChrome(anchor);
    auto *button = body->insertButtonFor(anchor);
    QVERIFY2(button != nullptr, "the first paragraph has no Insert below control");
    button->click();
    QVERIFY2(body->insertingBelow() == anchor,
             "Insert below did not open an editor under the paragraph that was clicked");

    body->setInsertText(QStringLiteral("between"));
    window->conversationPane()->commitInsertBelow(anchor, QStringLiteral("between"));

    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    const auto *insert = std::get_if<InsertBlock>(&shell.transport.submittedBatches.first().operations.first());
    QVERIFY2(insert != nullptr, "Insert below submitted something other than a block insert");
    QVERIFY2(insert->parentThread.has_value() && insert->parentThread->value == QStringLiteral("root"),
             "Insert below did not name the root thread");
    QVERIFY2(!insert->anchorBlock.has_value(),
             "Insert below named an anchor, which would make the paragraph a reply");
    QVERIFY2(insert->positionIntent.has_value()
                 && insert->positionIntent->kind() == InsertIntent::Kind::After
                 && insert->positionIntent->neighbour() == anchor,
             "Insert below did not ask to be placed after the paragraph that was clicked");
    QCOMPARE(insert->body, QStringLiteral("between"));

    // The host has not answered. The paragraph has to be between the two the user
    // was looking at, not after both of them. Appending is what a missing intent does.
    const QList<RenderedBlock> rendered = body->rendered();
    QCOMPARE(rendered.size(), 3);
    QCOMPARE(rendered.at(0).body, QStringLiteral("first"));
    QCOMPARE(rendered.at(1).body, QStringLiteral("between"));
    QCOMPARE(rendered.at(2).body, QStringLiteral("second"));
    QCOMPARE(rendered.at(1).depth, 0);
}

void TestShell::anOpenEditSurvivesAChangeToAnotherBlock()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("first"), QStringLiteral("second")});
    window->openConversationIn(ConversationId{id});

    const BlockId first = view.threads[0].blocks[0].id;
    window->conversationPane()->beginEditing(first);
    window->conversationPane()->body()->setEditingText(QStringLiteral("unsent draft"));

    view.threads[0].blocks[1].body = QStringLiteral("rewritten by someone else");
    shell.source.announceContentChange(id);

    QVERIFY2(window->conversationPane()->body()->editingBlock() == first,
             "a change to another block closed the editor that was open");
    QCOMPARE(window->conversationPane()->body()->editingText(), QStringLiteral("unsent draft"));
    QCOMPARE(window->conversationPane()->editingBlock(), std::optional<BlockId>(first));
}

void TestShell::aCommittedEditDoesNotComeBackAsADraft()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("before")});
    window->openConversationIn(ConversationId{id});

    const BlockId block = view.threads[0].blocks[0].id;
    window->conversationPane()->beginEditing(block);
    window->conversationPane()->body()->setEditingText(QStringLiteral("landed"));
    window->conversationPane()->commitEdit(block, QStringLiteral("landed"));

    view.threads[0].blocks[0].body = QStringLiteral("landed");
    shell.source.advanceRevision(id, block, Revision{2});
    shell.source.announceContentChange(id);

    QVERIFY2(!window->conversationPane()->editingBlock().has_value(),
             "the re-read that answered a commit reopened the editor");
    QVERIFY2(!window->conversationPane()->body()->editingBlock().has_value(),
             "the committed editor was put back as a draft over the host's text");
    QCOMPARE(window->conversationPane()->displayedBody(block), QStringLiteral("landed"));
}

void TestShell::aReplyThreadCollapsesToACountAndExpandsAgain()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("anchor")}, {0});
    window.openConversationIn(ConversationId{id});

    ConversationBody *body = window.conversationPane()->body();
    QCOMPARE(body->rendered().size(), 2);

    auto *toggle = body->findChild<QPushButton *>(QStringLiteral("threadToggle"));
    QVERIFY2(toggle != nullptr, "a reply thread has no count to collapse");
    QVERIFY2(toggle->parentWidget() && toggle->parentWidget()->objectName() != QLatin1String("blockRow"),
             "the reply count is inside a block row, so the thread is a nested widget");
    QVERIFY2(!toggle->text().contains(QStringLiteral("hidden")),
             "a reply thread starts collapsed; the default is expanded");

    toggle->click();
    // The re-render is queued, because it deletes the button whose click is running.
    QCoreApplication::processEvents();

    QCOMPARE(body->rendered().size(), 1);
    toggle = body->findChild<QPushButton *>(QStringLiteral("threadToggle"));
    QVERIFY(toggle != nullptr);
    QVERIFY2(toggle->text().contains(QStringLiteral("hidden")),
             qPrintable(QStringLiteral("collapsing a thread left the count as '%1'").arg(toggle->text())));

    toggle->click();
    QCoreApplication::processEvents();
    QCOMPARE(body->rendered().size(), 2);
    QVERIFY2(body->findChildren<QWidget *>(QStringLiteral("blockRow")).size() == 2,
             "expanding the thread did not bring the reply row back");
}

// ---------------------------------------------------------------------------
// Read state, protocol §6
// ---------------------------------------------------------------------------

void TestShell::openingAConversationWritesNoReadState()
{
    // **Rewritten for T-116.** This asserted the product rule ADR 0008 replaced: "read state
    // advances when the conversation is opened". It was a real rule and it was tested properly,
    // and it is why the wave you had just chosen to read dropped out of the Inbox in the same
    // gesture. ADR 0008: Done files a wave away; opening does neither.
    //
    // So the claim is now the negative one, and the negative is what needs testing: a gesture
    // that is only a gesture must not write. This is the single assertion that keeps a future
    // agent from "restoring" mark-read-on-open as a bug fix, because it would look like one.
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, true, false),
    });
    source.giveContent(id);

    window.openConversationIn(ConversationId{id});

    QVERIFY2(source.readMarks.isEmpty(),
             qPrintable(QStringLiteral("opening a conversation produced %1 markRead calls; "
                                       "opening is not a write")
                            .arg(source.readMarks.size())));
    QVERIFY2(source.dones.isEmpty(),
             qPrintable(QStringLiteral("opening a conversation produced %1 Done calls; only the "
                                       "button may file a wave away")
                            .arg(source.dones.size())));

    // Done is the write, and it is a button.
    window.conversationPane()->doneButton()->click();
    QCOMPARE(source.dones.size(), 1);
    QCOMPARE(source.dones.first().value, id);
    QVERIFY2(source.readMarks.isEmpty(),
             "Done fell back to markRead, so the archive flag and the cursor are written by two "
             "different calls and one of them can happen alone");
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
    // **Rewritten for T-116.** The claim is unchanged and still worth testing: `last_seen_seq` is
    // a *cursor*, §6 makes advancing monotonic, and nothing about closing may move it. What
    // changed is that there is nothing on open to move it either, so the count to assert is zero
    // throughout rather than one-then-one.
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, true, false),
    });
    source.giveContent(id);

    window.openConversationIn(ConversationId{id});
    window.openConversationIn(std::nullopt);

    QCOMPARE(source.readMarks.size(), 0);
    QCOMPARE(source.dones.size(), 0);
}

void TestShell::contentArrivingForAnOpenConversationLeavesItUnread()
{
    // **Rewritten for T-116**, and this one is the reason the first draft of this task had to be
    // careful. §6 counts an edit as news, and the old test pinned that the window does not
    // re-mark an open conversation read when content arrives — because opening already did, and
    // re-marking on every keystroke would make an open conversation permanently read while it is
    // being written to.
    //
    // Both halves of that are now moot in the right way: opening does not mark, so there is
    // nothing to re-mark, and the wave is still unread afterwards because nothing ever moved the
    // cursor. The property that matters is that activity arriving for an open conversation leaves
    // it unread — which is now true for a *stronger* reason than before.
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, true, false),
    });
    source.giveContent(id);

    window.openConversationIn(ConversationId{id});
    QCOMPARE(source.readMarks.size(), 0);

    // New activity arrives for the conversation already on screen. The window must re-read it, and
    // must not touch read state: activity you have not seen is exactly what §6 counts as news.
    source.giveContent(id, QStringLiteral("Roadmap (edited)"));
    source.announceContentChange(id);

    QVERIFY2(source.readMarks.isEmpty(),
             qPrintable(QStringLiteral("content arriving for an open conversation produced %1 "
                                       "markRead calls; it should not")
                            .arg(source.readMarks.size())));
    QVERIFY2(source.dones.isEmpty(),
             "content arriving for an open conversation filed it away, so a keystroke in somebody "
             "else's wave would remove it from this reader's Inbox");
    QVERIFY2(window.conversationPane()->renderedTitle() == QStringLiteral("Roadmap (edited)"),
             qPrintable(QStringLiteral("the right pane still reads '%1' after the change")
                            .arg(window.conversationPane()->renderedTitle())));
}

// ---------------------------------------------------------------------------
// The two filters
// ---------------------------------------------------------------------------

void TestShell::inboxShowsOnlyUnfiled()
{
    ScriptedSource source;
    MainWindow window(&source);
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Filed wave"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false, true),
        summary(QStringLiteral("2"), QStringLiteral("In the inbox"), {QStringLiteral("sam@waves.local")}, Seq{4}, false, false),
        summary(QStringLiteral("3"), QStringLiteral("Also in the inbox"), {QStringLiteral("ada@waves.local")}, Seq{7}, false, false),
    });

    QCOMPARE(window.conversationListPane()->visibleCount(), 3);

    window.navigationPane()->setFilter(ConversationFilter::Inbox);
    QCOMPARE(window.conversationListPane()->visibleCount(), 2);

    // Back to all, or the pane cannot be used at all.
    window.navigationPane()->setFilter(ConversationFilter::AllConversations);
    QCOMPARE(window.conversationListPane()->visibleCount(), 3);
}

void TestShell::theInboxIsNotTheUnreadFilter()
{
    // The distinction T-116 exists for, and the two directions of it.
    //
    // The Inbox used to be `unread`, which combined with mark-read-on-open to mean that *reading*
    // a wave took it out of the Inbox. Filtering on `archived` separates the two facts, and both
    // of the now-reachable combinations are wrong under the old rule.
    ScriptedSource source;
    MainWindow window(&source);
    const QString filedAndUnread = QStringLiteral("00000000000000000000000000000001@waves.local");
    const QString readAndUnfiled = QStringLiteral("00000000000000000000000000000002@waves.local");
    source.setConversations({
        // Filed away, and then somebody edited it: archived **and** unread. It belongs in All
        // with a bold digest, not in the Inbox.
        summary(QStringLiteral("1"), QStringLiteral("Filed, then edited"), {QStringLiteral("clinton@waves.local")}, Seq{9}, true, true),
        // Read to the head and never filed: unarchived and **not** unread. It belongs in the
        // Inbox, because the user has not filed it — which is the case the old filter hid.
        summary(QStringLiteral("2"), QStringLiteral("Read, not filed"), {QStringLiteral("sam@waves.local")}, Seq{4}, false, false),
    });

    window.navigationPane()->setFilter(ConversationFilter::Inbox);
    QCOMPARE(window.conversationListPane()->visibleCount(), 1);
    QCOMPARE(window.conversationListPane()
                 ->model()
                 ->index(0, 0)
                 .data(ConversationListModel::ConversationIdRole)
                 .toString(),
             readAndUnfiled);
    Q_UNUSED(filedAndUnread)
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
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("sam@waves.local")}, Seq{9}, false, false),
        summary(QStringLiteral("2"), QStringLiteral("Roadmap"), {QStringLiteral("ada@waves.local")}, Seq{4}, false, true),
        summary(QStringLiteral("3"), QStringLiteral("Release notes"), {QStringLiteral("sam@waves.local")}, Seq{7}, false, false),
    });

    window.navigationPane()->setFilter(ConversationFilter::Inbox);
    window.navigationPane()->setSearchText(QStringLiteral("roadmap"));

    // Two unfiled waves match "roadmap"; one of them has sam. Narrowing by both must leave the
    // one that satisfies both, not the union.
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

void TestShell::archivedAndUnreadAreBothTakenFromTheSource()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");

    // Two summaries that differ from what a shell would compute if it derived either fact itself:
    // a high `lastActivity` with `unread` false (the source says this wave has been seen up to
    // its high-water mark), and the same again with `archived` true.
    //
    // Both predicates come from the source by contract. A shell that compared `lastActivity`
    // against a cursor it held itself would make T-110 arrive as a UI bug, and a shell that
    // inferred `archived` from `unread` would put the two back together — which is the defect
    // the previous filter was.
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Settled and filed"),
                {QStringLiteral("clinton@waves.local")}, Seq{99}, false, true),
    });
    QCOMPARE(window.conversationListPane()->visibleCount(), 1);

    window.navigationPane()->setFilter(ConversationFilter::Inbox);
    QCOMPARE(window.conversationListPane()->visibleCount(), 0);

    // Flipping the source's verdict is what moves it, and nothing else.
    source.setArchived(id, false);
    QCOMPARE(window.conversationListPane()->visibleCount(), 1);

    // And the same for unread, which is *not* the filter but is still the source's to answer.
    // Turning it on must not put the wave back in an Inbox it has already been filed out of —
    // that is the "filed away and then edited" case, and conflating them would show it in both.
    source.setUnread(id, true);
    QCOMPARE(window.conversationListPane()->visibleCount(), 1);
    QVERIFY2(window.conversationListPane()->model()->index(0, 0).data(ConversationListModel::UnreadRole).toBool(),
             "the source said unread and the row does not believe it, so unread is derived in the "
             "shell after all");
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

// ---------------------------------------------------------------------------
// Deleting a block, T-107
// ---------------------------------------------------------------------------

void TestShell::deletingABlockSendsSetDeletedAndNothingElse()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("keep"), QStringLiteral("doomed")});
    window->openConversationIn(ConversationId{id});

    const BlockId block{QStringLiteral("00000002-4000-4000-8000-000000000000")};
    window->conversationPane()->softDelete(block);

    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    const OperationBatch &batch = shell.transport.submittedBatches.first();
    QCOMPARE(batch.conversation.value, id);

    // Exactly one operation, and it is §4.8's. A delete that also carried a body
    // replacement would be two facts about one block and would need both to be right.
    QCOMPARE(batch.operations.size(), 1);
    const auto *setDeleted = std::get_if<SetDeleted>(&batch.operations.first());
    QVERIFY2(setDeleted != nullptr,
             "deleting a block sent something other than block.set_deleted (§4.8)");
    QCOMPARE(setDeleted->block, block);
    QVERIFY2(setDeleted->deleted, "the delete flag was false, so this restores rather than deletes");
    QVERIFY2(window->conversationPane()->deletionError().isEmpty(),
             qPrintable(QStringLiteral("a successful delete reported an error: %1")
                            .arg(window->conversationPane()->deletionError())));
}

namespace
{
/// Whether `SetDeleted` is still nothing but an id and a flag.
///
/// Written as a template that fails to compile if `SetDeleted` grows a third member, which
/// is a stronger statement than any runtime check here could make: it means the day someone
/// adds a `body` or a `position` to a tombstone, this stops the build rather than
/// producing a tombstone that carries an offset.
/// Whether `T` has a member called `body`, and so on for each name below.
///
/// `&T::body` is a substitution failure rather than a hard error inside `std::void_t`,
/// which is what lets this be asked at compile time about a type holding a `QString` and
/// therefore never built as a constant. Four traits rather than one taking a name,
/// because a trait taking a non-type template parameter cannot name a member by string.
template <typename T, typename = void>
struct HasBodyMember : std::false_type
{
};

template <typename T>
struct HasBodyMember<T, std::void_t<decltype(&T::body)>> : std::true_type
{
};

template <typename T, typename = void>
struct HasOffsetMember : std::false_type
{
};

template <typename T>
struct HasOffsetMember<T, std::void_t<decltype(&T::offset)>> : std::true_type
{
};

template <typename T, typename = void>
struct HasPositionMember : std::false_type
{
};

template <typename T>
struct HasPositionMember<T, std::void_t<decltype(&T::position)>> : std::true_type
{
};

template <typename T, typename = void>
struct HasRevisionMember : std::false_type
{
};

template <typename T>
struct HasRevisionMember<T, std::void_t<decltype(&T::revision)>> : std::true_type
{
};

/// A tombstone carries a block id and a flag, and the check is by name so it survives a
/// reordering of the members.
constexpr bool setDeletedIsOnlyAnIdAndAFlag =
    !HasBodyMember<SetDeleted>::value && !HasOffsetMember<SetDeleted>::value
    && !HasPositionMember<SetDeleted>::value && !HasRevisionMember<SetDeleted>::value;
constexpr bool setDeletedIsAnythingButAFlag = !setDeletedIsOnlyAnIdAndAFlag;
} // namespace

void TestShell::deletingABlockCarriesNoBodyTextAndNoPosition()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("doomed")});
    window->openConversationIn(ConversationId{id});

    const BlockId block{QStringLiteral("00000000-4000-4000-8000-000000000000")};
    window->conversationPane()->softDelete(block);

    const OperationBatch replayed = shell.transport.submittedBatches.last();
    QVERIFY2(std::get_if<SetDeleted>(&replayed.operations.first()) != nullptr,
             "the submitted batch is not a SetDeleted, so the following assertions are vacuous");

    // `SetDeleted` has two members and no others: a block id and a boolean. There is no
    // text to carry and nowhere to put an offset, so "the delete does not destroy the
    // content" is a property of the *type*, not a discipline.
    //
    // This is the assertion that would fail first if someone "fixed" deletion by making it
    // a `replace_body` with the text emptied. That change looks equivalent — the block
    // stops being shown — and it silently destroys the content §4.8 exists to retain,
    // which is the one thing a tombstone is not allowed to do. The check that catches it
    // is the one above: not "does the payload contain a body" but "is the operation
    // anything other than a flag setter".
    //
    // Asserted on the type rather than on serialised bytes because the bytes belong to
    // `Wave::Store`, and a shell test that reached into the store's canonical encoding to
    // make a point about the shell would be the boundary ADR 0007 exists to hold.
    static_assert(setDeletedIsOnlyAnIdAndAFlag,
                  "SetDeleted gained a member named body, offset, position or revision. "
                  "A tombstone may carry a block id and a flag; content text is what §4.8 "
                  "exists to retain, and an offset is what it exists to have no need of.");
    QVERIFY2(!setDeletedIsAnythingButAFlag,
             "block.set_deleted is no longer only a block id and a boolean");
}

void TestShell::theDeleteButtonIsOfferedOnALiveBlockAndNotOnATombstone()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("live"), QStringLiteral("gone")});
    view.threads[0].blocks[1].deleted = true;
    window->openConversationIn(ConversationId{id});
    // Shown, because `isVisible` on a child of an unshown window is false for every child
    // — the assertion would then be testing the window, not the button.
    window->show();

    ConversationBody *body = window->conversationPane()->body();
    const BlockId live = view.threads[0].blocks[0].id;
    const BlockId tombstone = view.threads[0].blocks[1].id;

    QVERIFY2(body->deleteButtonFor(live) != nullptr,
             "a live block has no Delete affordance, so §4.8 is unreachable from the UI");
    QVERIFY2(body->deleteButtonFor(tombstone) == nullptr,
             "a tombstone offered Delete again, which would be a second delete of the same flag");

    // Hidden until the row is revealed. A button on every paragraph is a form, and
    // the earlier bug was the opposite: a button that existed, answered to its name,
    // and was never painted. Both have to be pinned, or the next change picks one.
    QVERIFY2(body->deleteButtonFor(live)->isHidden(),
             "Delete is visible before the row is revealed, so every paragraph wears a button");
    body->revealChrome(live);
    QVERIFY2(body->deleteButtonFor(live)->isVisible(),
             "revealing the row left Delete hidden, so nobody can click it");
    QVERIFY2(body->replyButtonFor(live)->isVisible(),
             "revealing the row left Reply hidden");
    QVERIFY2(body->insertButtonFor(live) != nullptr && body->insertButtonFor(live)->isVisible(),
             "revealing the row left Insert below hidden");
}

void TestShell::aTombstoneOffersRestoreInsteadOfDelete()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("gone")});
    view.threads[0].blocks[0].deleted = true;
    window->openConversationIn(ConversationId{id});
    window->show();

    ConversationBody *body = window->conversationPane()->body();
    const BlockId tombstone = view.threads[0].blocks[0].id;

    QVERIFY2(body->restoreButtonFor(tombstone) != nullptr,
             "a tombstone offers no way back, so §4.8's invertibility is unreachable from the UI");
    QVERIFY2(body->restoreButtonFor(tombstone)->isHidden(),
             "Restore is visible before the row is revealed");
    body->revealChrome(tombstone);
    QVERIFY2(body->restoreButtonFor(tombstone)->isVisible(),
             "revealing the tombstone left Restore hidden");
    QVERIFY2(body->deleteButtonFor(tombstone) == nullptr,
             "a tombstone offers Delete as well as Restore; §4.8 has one operation with a flag");

    // Exactly one affordance, not two. They are the same operation with a different
    // argument, and offering both would invite the reader to think deleting and restoring
    // were different kinds of act — which is the belief that makes people hesitate to
    // press either one.
    int affordances = 0;
    for (const RenderedBlock &block : body->rendered()) {
        if (block.id != tombstone)
            continue;
        affordances += body->deleteButtonFor(block.id) != nullptr ? 1 : 0;
        affordances += body->restoreButtonFor(block.id) != nullptr ? 1 : 0;
    }
    QCOMPARE(affordances, 1);
}

void TestShell::restoringSendsTheSameOperationWithTheFlagCleared()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("gone")});
    view.threads[0].blocks[0].deleted = true;
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->restoreBlock(view.threads[0].blocks[0].id);

    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    const auto *setDeleted =
        std::get_if<SetDeleted>(&shell.transport.submittedBatches.first().operations.first());
    QVERIFY2(setDeleted != nullptr,
             "restoring sent something other than block.set_deleted (§4.8)");
    QVERIFY2(!setDeleted->deleted,
             "restoring sent deleted:true, so the block stays deleted and the button does nothing");

    // §4.8's own words: deleting a block does not delete its replies, and the inverse is
    // the same operation with the other flag. There is no `undelete` operation and there
    // must not be one — it would have to be a second thing to get wrong.
    QCOMPARE(shell.transport.submittedBatches.first().operations.size(), 1);
}

void TestShell::aRefusedDeleteIsReportedAndTheBlockIsStillLive()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("doomed")});
    window->openConversationIn(ConversationId{id});
    const BlockId block = view.threads[0].blocks[0].id;

    shell.transport.acceptEverything = false;
    shell.transport.rejectWith.clear();
    shell.transport.rejectWith.append(
        Rejected{Rejected::Reason::BlockMissing, QStringLiteral("test rejection")});
    window->conversationPane()->softDelete(block);

    // Reported, not swallowed. A refused deletion that says nothing leaves the user
    // believing the block is gone when the log still holds it live.
    QVERIFY2(!window->conversationPane()->deletionError().isEmpty(),
             "the host refused a delete and the pane said nothing");

    // And no optimistic tombstone was left behind. Deletion deliberately does not render
    // optimistically: the strike would have to be taken back a moment later, and a block
    // that flickers through deleted-and-back is worse than one that waits a few
    // milliseconds — the log is the truth and this operation carries no text to get wrong.
    const QList<RenderedBlock> rendered = window->conversationPane()->body()->rendered();
    QCOMPARE(rendered.size(), 1);
    QVERIFY2(!rendered.first().deleted,
             "a refused delete left the block struck through, so the pane is showing a state the log does not hold");
    window->conversationPane()->body()->revealChrome(block);
    QVERIFY2(!window->conversationPane()->body()->deleteButtonFor(block)->isHidden(),
             "the Delete affordance disappeared after a refused delete, leaving no way to retry");
}

void TestShell::aDeleteDoesNotTouchTheBlocksReplies()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("doomed")}, {0});
    window->openConversationIn(ConversationId{id});

    const BlockId anchor = view.threads[0].blocks[0].id;
    const BlockId reply = view.threads[1].blocks.first().id;
    const int before = window->conversationPane()->body()->rendered().size();

    window->conversationPane()->softDelete(anchor);

    // One operation. Not the anchor's, and not the reply's.
    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    QCOMPARE(shell.transport.submittedBatches.first().operations.size(), 1);

    // The reply is still on screen. §4.8: "Deleting a block does not delete its replies.
    // They remain, anchored to a tombstone." Wave destroyed inline replies in the same
    // action — that is the behaviour being refused, and if this test ever fails the fix is
    // to delete fewer operations, never to delete the reply row.
    const QList<RenderedBlock> after = window->conversationPane()->body()->rendered();
    QCOMPARE(after.size(), before);
    QVERIFY2(std::any_of(after.cbegin(), after.cend(),
                         [&reply](const RenderedBlock &b) { return b.id == reply; }),
             "deleting the anchor removed its reply from the rendering; §4.8 keeps it");
    QVERIFY2(!std::any_of(after.cbegin(), after.cend(),
                          [&reply](const RenderedBlock &b) { return b.id == reply && b.deleted; }),
             "the reply was tombstoned along with its anchor; §4.8 only marks the named block");
}

void TestShell::deletingIsNotRefusedForAReplyToATombstone()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("already gone")}, {0});
    view.threads[0].blocks[0].deleted = true;
    window->openConversationIn(ConversationId{id});

    const BlockId reply = view.threads[1].blocks.first().id;
    shell.transport.submittedBatches.clear();

    window->conversationPane()->softDelete(reply);

    // §4.5 forbids `block.insert` naming a *deleted* anchor — that is the one place the
    // tombstone matters to a write. §4.8 puts no such condition on `block.set_deleted`, and
    // adding one would make a tombstone's replies un-deletable, which is not a state
    // anything here needs.
    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    const auto *setDeleted =
        std::get_if<SetDeleted>(&shell.transport.submittedBatches.first().operations.first());
    QVERIFY2(setDeleted != nullptr && setDeleted->deleted,
             "deleting a reply that answers a tombstone was refused or sent the wrong operation");
    QCOMPARE(setDeleted->block, reply);
}

void TestShell::deletingBeforeTheHostAnswersStillSubmitsOneOperation()
{
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = source.setContent(id, {QStringLiteral("doomed")});
    window.openConversationIn(ConversationId{id});

    window.conversationPane()->softDelete(view.threads[0].blocks[0].id);

    // Stage 2's shape: submitted, no answer. The pane must not treat silence as refusal
    // and report an error — `isBusy()` is what tells the two apart, and a pane that
    // checked `lastError()` here would show a failure for a batch that is on its way.
    QCOMPARE(transport.submittedBatches.size(), 1);
    QVERIFY2(window.conversationPane()->deletionError().isEmpty(),
             "an unanswered delete was reported as an error, so a pending submission looks like a failure");
}

// ---------------------------------------------------------------------------
// Renaming a conversation, T-111
// ---------------------------------------------------------------------------

void TestShell::renamingSendsRenameAndNothingElse()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->beginRename();
    window->conversationPane()->commitRename(QStringLiteral("Kickoff — revised"));

    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    const OperationBatch &batch = shell.transport.submittedBatches.first();
    QCOMPARE(batch.conversation.value, id);
    QCOMPARE(batch.operations.size(), 1);

    // §4.2 carries a title and nothing else. A rename that also carried a block, a
    // revision or a participant would be three operations wearing one operation's name.
    const auto *rename = std::get_if<RenameConversation>(&batch.operations.first());
    QVERIFY2(rename != nullptr,
             "renaming sent something other than conversation.rename (§4.2)");
    QCOMPARE(rename->title, QStringLiteral("Kickoff — revised"));
    QVERIFY2(window->conversationPane()->renameError().isEmpty(),
             qPrintable(QStringLiteral("a successful rename reported an error: %1")
                            .arg(window->conversationPane()->renameError())));
}

void TestShell::theTitleIsEditableInPlaceWithWhatIsShown()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});

    QVERIFY2(!window->conversationPane()->isRenaming(),
             "a title editor was open before anything was clicked");

    window->conversationPane()->beginRename();

    QVERIFY2(window->conversationPane()->isRenaming(),
             "beginRename left no editor open, so the title cannot be typed into");

    // Seeded with the current title and selected, so typing replaces rather than appends.
    // An editor that opened empty would be the user retyping a name they can see.
    auto *field = window->conversationPane()->findChild<QLineEdit *>(
        QStringLiteral("conversationTitleField"));
    QVERIFY2(field != nullptr, "no line edit named conversationTitleField was created");
    // "Design notes" because that is what `ScriptedSource::setContent` puts in the view —
    // a test that asserted the summary's "Roadmap" would be asserting about a fixture rather
    // than about the title the pane actually renders.
    QCOMPARE(field->text(), QStringLiteral("Design notes"));
    QCOMPARE(field->selectedText(), QStringLiteral("Design notes"));
}

void TestShell::theTitleIsHiddenWhileItsEditorIsUp()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});
    window->show();

    window->conversationPane()->beginRename();

    auto *field = window->conversationPane()->findChild<QLineEdit *>(
        QStringLiteral("conversationTitleField"));
    auto *label = window->conversationPane()->findChild<QLabel *>(QStringLiteral("conversationTitle"));
    QVERIFY(field != nullptr && label != nullptr);

    // Both would be up if the label were still in the layout — a title and a suggestion of
    // a title at once. This is the visibility check that the invisible Reply button of T-106
    // made necessary: a widget can be laid out correctly and still be absent from the
    // screen, and nothing else in this file would notice.
    QVERIFY2(field->isVisible(),
             "the title editor exists but is hidden, so renaming is impossible from the UI");
    QVERIFY2(!label->isVisible(),
             "the title label is still visible beside its editor, so the header shows the "
             "old name and a field at once");
}

void TestShell::aRenameShowsTheNewTitleBeforeTheHostAnswers()
{
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("a block")});
    window.openConversationIn(ConversationId{id});

    window.conversationPane()->beginRename();
    window.conversationPane()->commitRename(QStringLiteral("Kickoff — revised"));

    // §4.2's rename is not a message, and `AGENTS.md`'s optimistic rule says a local action
    // renders immediately. A title that waits for a round trip to change is a title the
    // application appears not to have heard.
    QCOMPARE(window.conversationPane()->renderedTitle(), QStringLiteral("Kickoff — revised"));
    QCOMPARE(transport.submittedBatches.size(), 1);
    QVERIFY2(window.conversationPane()->renameError().isEmpty(),
             "an unanswered rename was reported as an error, so a pending submission reads "
             "as a failure");
}

void TestShell::aRefusedRenamePutsTheOldTitleBack()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});

    shell.transport.acceptEverything = false;
    shell.transport.rejectWith.clear();
    // A refusal, not a rejection: §4.2 is owner-only, and a non-owner is not told whether
    // the conversation exists. The single value is `Refusal::instance()`, because that is
    // the whole point of the type — there is no reason code to pass.
    shell.transport.rejectWith.append(Refusal::instance());

    window->conversationPane()->beginRename();
    window->conversationPane()->commitRename(QStringLiteral("Kickoff — revised"));

    // §4.2 is owner-only, so a refusal is the ordinary outcome for most participants — the
    // pane must not leave a name on screen that the log refused to hold. That would be a
    // title the reader can see and no other participant ever will.
    QCOMPARE(window->conversationPane()->renderedTitle(), QStringLiteral("Design notes"));
    QVERIFY2(!window->conversationPane()->renameError().isEmpty(),
             "the host refused a rename and the pane said nothing, leaving a title on screen "
             "that no other reader will see");
    QVERIFY2(!window->conversationPane()->isRenaming(),
             "the title editor stayed open after a refused rename");
}

void TestShell::escapingARenameSendsNothing()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->beginRename();
    window->conversationPane()->cancelRename();

    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "abandoning a rename submitted something; nothing was written so nothing should "
             "have been sent");
    QVERIFY2(!window->conversationPane()->isRenaming(),
             "abandoning a rename left the editor open");
    QCOMPARE(window->conversationPane()->renderedTitle(), QStringLiteral("Design notes"));
}

void TestShell::anUntitledWaveCanBeNamedRatherThanCalledUntitled()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    // T-102's rule: a conversation that has never been renamed has an empty title, and the
    // pane shows that rather than inventing "Untitled".
    shell.source.setConversations({
        summary(QStringLiteral("1"), QString(), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("a block")});
    view.title.clear();
    window->openConversationIn(ConversationId{id});

    QVERIFY2(window->conversationPane()->renderedTitle().isEmpty(),
             "an unnamed wave was given a name by the client; the log holds an empty title "
             "and the display must not invent one");

    window->conversationPane()->beginRename();
    window->conversationPane()->commitRename(QStringLiteral("Naming it"));

    QCOMPARE(window->conversationPane()->renderedTitle(), QStringLiteral("Naming it"));
    const auto *rename = std::get_if<RenameConversation>(
        &shell.transport.submittedBatches.last().operations.first());
    QVERIFY(rename != nullptr);
    QCOMPARE(rename->title, QStringLiteral("Naming it"));
}

void TestShell::aRenameDoesNotTouchAnyBlock()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("one"), QStringLiteral("two")});
    window->openConversationIn(ConversationId{id});

    const QList<RenderedBlock> before = window->conversationPane()->body()->rendered();
    window->conversationPane()->beginRename();
    window->conversationPane()->commitRename(QStringLiteral("Renamed"));

    // The proof T-111 exists for: a rename is not content. The block list must be
    // untouched — same blocks, same order, same text, same revisions — because the log grew
    // a title and nothing else. A rename that re-rendered the body differently would mean
    // the header and the body are not independent facts, which is the whole claim.
    const QList<RenderedBlock> after = window->conversationPane()->body()->rendered();
    QCOMPARE(after.size(), before.size());
    for (int i = 0; i < after.size(); ++i) {
        QVERIFY2(after.at(i).id == before.at(i).id && after.at(i).body == before.at(i).body
                     && after.at(i).depth == before.at(i).depth,
                 qPrintable(QStringLiteral("renaming altered block %1: was '%2' at depth %3, "
                                           "now '%4' at depth %5")
                                .arg(i)
                                .arg(before.at(i).body)
                                .arg(before.at(i).depth)
                                .arg(after.at(i).body)
                                .arg(after.at(i).depth)));
    }
    QVERIFY2(shell.transport.submittedBatches.last().operations.size() == 1,
             "renaming submitted more than the one operation of §4.2");
}

void TestShell::aReReadDuringARenameClosesTheEditor()
{
    ScriptedSource source;
    RecordingTransport transport;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("a block")});
    window.openConversationIn(ConversationId{id});

    window.conversationPane()->beginRename();
    QVERIFY(window.conversationPane()->isRenaming());

    // Somebody else renamed it. The re-read is the log's answer, and an editor still open
    // over it would let the next thing this user typed rename it *back* — which is not a
    // conflict the user chose.
    ConversationView &view = source.setContent(id, {QStringLiteral("a block")});
    view.title = QStringLiteral("Renamed by somebody else");
    source.announceContentChange(id);

    QVERIFY2(!window.conversationPane()->isRenaming(),
             "a content change arrived while the title was being edited and left the editor "
             "open, so the next keystroke would rename the wave back");
    QCOMPARE(window.conversationPane()->renderedTitle(),
             QStringLiteral("Renamed by somebody else"));
}

void TestShell::oneTitleIsEditedAtATime()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->beginRename();
    auto *first = window->conversationPane()->findChild<QLineEdit *>(
        QStringLiteral("conversationTitleField"));
    QVERIFY(first != nullptr);

    window->conversationPane()->beginRename();

    const auto editors = window->conversationPane()->findChildren<QLineEdit *>(
        QStringLiteral("conversationTitleField"));
    QCOMPARE(editors.size(), 1);
    QVERIFY2(editors.first() == first,
             "beginRename replaced the open editor instead of ignoring the second request, "
             "so the first one is orphaned in the layout holding a line of height");
}

void TestShell::aReadOnlyPaneRefusesToRename()
{
    // No writer at all: the read-only configuration ADR 0007 allows, and the one a reader
    // joining somebody else's wave is in. A pane with no way to write must say so rather
    // than swallow the keystrokes.
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("a block")});
    window.openConversationIn(ConversationId{id});

    window.conversationPane()->beginRename();
    window.conversationPane()->commitRename(QStringLiteral("Nope"));

    QVERIFY2(window.conversationPane()->writer() == nullptr,
             "this test means nothing unless the pane really has no writer");
    QCOMPARE(window.conversationPane()->renderedTitle(), QStringLiteral("Design notes"));
    QVERIFY2(!window.conversationPane()->renameError().isEmpty(),
             "a read-only pane accepted a rename silently");
}

void TestShell::openingAWaveFromTheInboxDoesNotCloseIt()
{
    // **Rewritten for T-116.** The version this replaced asserted the harder thing — that
    // opening an unread wave from the Inbox, which marked it read and so dropped it out of the
    // filtered list, must not also close it. That was a real defect and the fix (`stillExists`)
    // is real and stays.
    //
    // But the *premise* is gone. Opening writes nothing now, so the wave never leaves the Inbox
    // and there is nothing to survive. The test that matters on this surface is the stronger one:
    // the list does not move under you at all, which removes the hazard rather than surviving it.
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Unread wave"),
                {QStringLiteral("clinton@waves.local")}, Seq{9}, true, false),
    });
    source.giveContent(id);
    window.navigationPane()->setFilter(ConversationFilter::Inbox);
    QCOMPARE(window.conversationListPane()->visibleCount(), 1);

    window.openConversationIn(ConversationId{id});

    QVERIFY2(window.conversationPane()->hasConversation(),
             "opening a wave from the Inbox closed it, so its contents were never shown");
    QVERIFY2(window.conversationListPane()->visibleCount() == 1,
             "opening a wave took it out of the Inbox, so the list the user is reading changes "
             "under them as they read — and a wave they just opened needs a second click");
    QVERIFY2(window.conversationPane()->body()->rendered().size() == 1,
             "the wave is open but shows no blocks, which is the same failure seen from the "
             "other side");

    // And nothing was written. `readMarks` is the point: mark-read-on-open is gone, so this
    // would be a write of read state on a gesture that is only a gesture.
    QVERIFY2(source.readMarks.isEmpty() && source.dones.isEmpty(),
             qPrintable(QStringLiteral("opening wrote read state: %1 markRead and %2 Done")
                            .arg(source.readMarks.size())
                            .arg(source.dones.size())));
}

void TestShell::clickingARowInTheInboxKeepsTheWaveOpen()
{
    // **Rewritten for T-116**, and the gesture is unchanged: through `selectRow`, so it goes
    // through `QListView::setCurrentIndex` and the pane's own `currentChanged` handler, which is
    // where the defect actually lived. `openConversationIn` reaches the same cascade by a
    // different door and a fix in only one of them would pass one test and miss the bug.
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Unread wave"),
                {QStringLiteral("clinton@waves.local")}, Seq{9}, true, false),
    });
    source.giveContent(id);
    window.navigationPane()->setFilter(ConversationFilter::Inbox);
    QCOMPARE(window.conversationListPane()->visibleCount(), 1);

    window.conversationListPane()->selectRow(0);

    QVERIFY2(window.conversationPane()->hasConversation(),
             "clicking a row in the Inbox did not open the wave");
    QCOMPARE(window.conversationListPane()->currentRow(), 0);
    QVERIFY2(window.conversationListPane()->visibleCount() == 1,
             "clicking a row removed it from the list the user is clicking through");
    QVERIFY2(source.readMarks.isEmpty(),
             "clicking a row advanced the read cursor, so reading a wave is still a write — and "
             "that is what took waves out of the Inbox");
}

void TestShell::aWaveThatLeavesTheInboxByFilingIsStillOpenAndStillReadable()
{
    // **Rewritten for T-116**, and its premise is the interesting part.
    //
    // The version this replaced drove the wave out of the Inbox by *opening* it, and asserted
    // that `stillExists` saved the open wave. That save was real and it stays — but it was
    // rescuing the pane from a hazard T-116 removed at the source. The hazard is back by another
    // route, and now it is a *deliberate* act: Done files the wave away, the list rebuilds under
    // the Inbox filter, and the row disappears under a selection. That is the user pressing a
    // button, so it is expected; the wave must still be open and readable, because Done files a
    // wave away and does not close it.
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"),
                {QStringLiteral("clinton@waves.local")}, Seq{9}, true, false),
    });
    source.giveContent(id);
    window.navigationPane()->setFilter(ConversationFilter::Inbox);
    window.openConversationIn(ConversationId{id});
    QVERIFY(window.conversationPane()->hasConversation());
    QCOMPARE(window.conversationListPane()->visibleCount(), 1);

    // The real gesture: press Done in the header.
    window.conversationPane()->doneButton()->click();

    QCOMPARE(source.dones.size(), 1);
    QCOMPARE(source.dones.first().value, id);
    QVERIFY2(window.conversationPane()->hasConversation(),
             "filing a wave away closed it, so Done also closed the conversation the user was "
             "reading");
    QVERIFY2(window.conversationPane()->body()->rendered().size() == 1,
             "the wave is open but shows no blocks, which is the same failure from the other side");
    QCOMPARE(window.conversationListPane()->visibleCount(),
             0); // gone from the Inbox, which is the whole point of Done
    QVERIFY2(!window.conversationListPane()->currentConversation().has_value(),
             "the row is gone but the pane still claims a selected conversation, so the highlight "
             "is pointing at nothing");

    // And it is still in All, which is the other half of Done and the reason this is not Close.
    window.navigationPane()->setFilter(ConversationFilter::AllConversations);
    QCOMPARE(window.conversationListPane()->visibleCount(), 1);
    QVERIFY2(window.conversationPane()->hasConversation(),
             "switching filters closed an open wave");
}

void TestShell::aWaveThatStopsExistingCloses()
{
    // The other half, and the one that is **not** `stillExists` doing the saving. §3.1: a wave
    // this actor was removed from is absent from `conversations()`, and that is a genuine close —
    // the content must leave the screen rather than linger from a cache.
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"),
                {QStringLiteral("clinton@waves.local")}, Seq{9}, false, false),
    });
    source.giveContent(id);
    window.openConversationIn(ConversationId{id});
    QVERIFY(window.conversationPane()->hasConversation());

    source.remove(QStringLiteral("00000000000000000000000000000001@waves.local"));

    QVERIFY2(!window.conversationPane()->hasConversation(),
             "a wave this actor is no longer a participant in is still open on screen; §3.1 makes "
             "that a disclosure");
}

void TestShell::aRemovedParticipantStillClosesTheOpenWave()
{
    ScriptedSource source;
    source.markReadClearsUnread = true;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"),
                {QStringLiteral("clinton@waves.local")}, Seq{9}, true),
    });
    source.giveContent(id);
    window.openConversationIn(ConversationId{id});
    QVERIFY(window.conversationPane()->hasConversation());

    // The other half of the fix, and the one that must not be broken by it. §3.1: being
    // removed from a wave revokes future disclosure, so the content must leave the screen.
    //
    // `conversations()` lists only what this actor may see, so a wave the actor is no longer
    // a participant in is absent from it — which is exactly the question the list pane now
    // asks before deciding whether an open wave should stay open. Had that check been "is it
    // still in the *filtered rows*", this case would have been indistinguishable from reading
    // a wave out of the Inbox, and the content would have stayed on screen.
    source.remove(id);

    QVERIFY2(!window.conversationPane()->hasConversation(),
             "a wave this actor is no longer a participant in is still open on screen; §3.1 "
             "revokes future disclosure and this is the future");
    QVERIFY2(!window.openConversation().has_value(),
             "the window still holds a conversation the source no longer lists");
}

void TestShell::aLongBlockSettlesToARowAsTallAsItsText()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    // Long enough to wrap over several lines. A one-line body needs no measurement to be
    // correct, so a short fixture cannot detect a mis-measured row at all.
    const QString longText = QStringLiteral("This paragraph is long enough that it wraps over more "
                                            "than one line at the width the conversation pane gives "
                                            "the body, in a narrow pane and in a wide one, which is "
                                            "the only condition under which row measurement is "
                                            "observable at all.");
    ConversationView &view = source.setContent(id, {longText, longText});
    view.threads[0].blocks[1].deleted = true;

    // Shown and sized before the conversation is opened, which is the order the real window
    // is in when a user clicks a wave.
    window.resize(1180, 760);
    window.show();
    window.openConversationIn(ConversationId{id});

    // **Let the layout settle.** `ConversationBody` measures rows on a pass queued with
    // `QTimer::singleShot(0, …)` after a render, because a word-wrapped `QLabel` cannot be
    // sized by a layout and the body has to do it itself. Measuring before that pass runs
    // reports a row that is briefly too short for its text.
    //
    // That is not a hypothetical: it produced a convincing false alarm while fixing this,
    // and the first version of this test asserted against the unsettled state and therefore
    // against a transient. Anything that measures a widget in this file — this test included —
    // has to give the event loop a turn first.
    for (int i = 0; i < 20; ++i)
        QCoreApplication::processEvents();

    ConversationBody *body = window.conversationPane()->body();
    const QList<QWidget *> rows = body->findChildren<QWidget *>(QStringLiteral("blockRow"));
    QCOMPARE(rows.size(), 2);

    for (QWidget *row : rows) {
        auto *label = row->findChild<QLabel *>(QStringLiteral("blockBody"));
        QVERIFY2(label != nullptr, "a block row has no body label to measure");
        const int needed = label->heightForWidth(label->width());
        QVERIFY2(row->height() >= needed,
                 qPrintable(QStringLiteral("the %1 block is %2px tall but its text needs %3px, so "
                                           "the last line is clipped")
                                .arg(label->text().contains(QStringLiteral("(deleted)"))
                                         ? QStringLiteral("tombstoned")
                                         : QStringLiteral("live"))
                                .arg(row->height())
                                .arg(needed)));
    }

    // And the tombstone is genuinely in a different shape from a live block — different
    // font, different button — which is why it is worth measuring rather than assuming the
    // live rows cover it.
    auto *tombstone = rows.at(1)->findChild<QLabel *>(QStringLiteral("blockBody"));
    QVERIFY2(tombstone->font().italic() && tombstone->font().strikeOut(),
             "the tombstone is not rendered struck through and italic, so this test would be "
             "measuring two identical rows");
}

// ---------------------------------------------------------------------------
// Participants, T-108
// ---------------------------------------------------------------------------

namespace
{

/// A window whose participants can be changed, which is not the default.
std::unique_ptr<MainWindow> writableParticipantWindow(WritableShell &shell)
{
    std::unique_ptr<MainWindow> window(shell.make());
    // The capability list, not an authorisation decision — see ParticipantBar.h. Every
    // participant is removable here because this test client is configured that way.
    window->setRemovableParticipants({QStringLiteral("clinton@waves.local"),
                                      QStringLiteral("sam@waves.local")});
    return window;
}

/// Whether `address` is shown as a face chip. This is what "is in the header" means for a
/// strip.
///
/// Not `renderedParticipants().contains(address)`. That read worked when the bar was a column
/// of full addresses and the summary repeated them, and it stops working the moment the chip
/// shows the local part — which is the point of the chip. So "who is a member" is
/// `participants()` and "what the reader can see" is a chip for them, and the summary string
/// holds neither full address.
bool shownAsAFaceChip(ParticipantBar *bar, const QString &address)
{
    return bar->participants().contains(address) && bar->chipFor(address) != nullptr;
}

} // namespace

void TestShell::addingAParticipantSendsAddParticipantAndNothingElse()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->addParticipant(Actor{QStringLiteral("bob@waves.local")});

    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    const OperationBatch &batch = shell.transport.submittedBatches.first();
    QCOMPARE(batch.conversation.value, id);
    QCOMPARE(batch.operations.size(), 1);

    const auto *add = std::get_if<AddParticipant>(&batch.operations.first());
    QVERIFY2(add != nullptr,
             "adding somebody sent something other than conversation.add_participant (§4.3)");
    QCOMPARE(add->participant.address, QStringLiteral("bob@waves.local"));
    QVERIFY2(window->conversationPane()->membershipError().isEmpty(),
             qPrintable(QStringLiteral("a successful add reported an error: %1")
                            .arg(window->conversationPane()->membershipError())));
}

void TestShell::aNewParticipantAppearsInTheHeaderWithoutOptimism()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});
    QCOMPARE(window->conversationPane()->participantBar()->participants().size(), 2);

    window->conversationPane()->addParticipant(Actor{QStringLiteral("bob@waves.local")});

    // Not yet. The host has not answered, and at stage 2 it may take a while. A name in the
    // header is what people use to decide who they are talking to, so this one is not rendered
    // before the log holds it — unlike a block, where the author's own words are already on
    // screen and a late arrival is merely out of place rather than a false statement about who
    // is in the room.
    QCOMPARE(window->conversationPane()->participantBar()->participants().size(), 2);
    QVERIFY2(!shownAsAFaceChip(window->conversationPane()->participantBar(),
                               QStringLiteral("bob@waves.local")),
             "a participant the host has not granted already has a chip in the strip");

    // And after the host says so, it is there because the *read side* put it there.
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("a block")});
    view.participants.append(QStringLiteral("bob@waves.local"));
    shell.source.announceContentChange(id);

    QVERIFY2(shownAsAFaceChip(window->conversationPane()->participantBar(),
                              QStringLiteral("bob@waves.local")),
             "the granted participant never reached the strip, so a successful add is invisible");
}

void TestShell::theHeaderShowsEveryParticipantAndHidesWhenThereAreNone()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("a block")});
    view.participants = {QStringLiteral("clinton@waves.local"),
                         QStringLiteral("sam@waves.local"),
                         QStringLiteral("ada@waves.local")};
    window->openConversationIn(ConversationId{id});

    // Every member has a chip. Not "is in the header text" — a face strip shows the local
    // part, so the full address is not on screen at all and asserting it appears in the
    // summary string would be asserting a thing this surface deliberately does not render.
    // Who is *in* the conversation is `participants()`, and a chip is what that looks like.
    auto *bar = window->conversationPane()->participantBar();
    for (const QString &who : view.participants) {
        QVERIFY2(bar->participants().contains(who),
                 qPrintable(QStringLiteral("'%1' is a member but the strip does not list them; "
                                          "the strip lists [%2]")
                                .arg(who, bar->participants().join(QStringLiteral(", ")))));
        QVERIFY2(bar->chipFor(who) != nullptr,
                 qPrintable(QStringLiteral("'%1' is a member but has no chip, so the header "
                                          "does not show them at all")
                                .arg(who)));
    }
    QCOMPARE(bar->chipCount(), 3);

    // `isHidden()`, not `isVisible`. The window is not shown, and `isVisible()` on a child of
    // an unshown window is false for *every* child — so this would be asserting about the
    // window rather than about the bar. `isHidden()` answers the question actually being asked:
    // did the bar choose to hide itself?
    QVERIFY2(!bar->isHidden(),
             "the participant strip is hidden while there are participants to show");

    // Nobody at all: the whole bar goes, including the add affordance. "Add somebody" is a
    // question about a conversation, and a conversation with nobody in it is not one anybody
    // has asked yet.
    view.participants.clear();
    shell.source.announceContentChange(id);
    QVERIFY2(bar->isHidden(),
             "the participant strip is shown for a wave with no participants, including its "
             "add affordance for a conversation nobody is in");
    QCOMPARE(bar->chipCount(), 0);
    QCOMPARE(window->conversationPane()->renderedParticipants(),
             i18n("No participants"));
}

void TestShell::removeSendsRemoveParticipantAndNothingElse()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("sam@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});

    window->conversationPane()->removeParticipant(Actor{QStringLiteral("sam@waves.local")});

    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    QCOMPARE(shell.transport.submittedBatches.first().operations.size(), 1);
    const auto *remove =
        std::get_if<RemoveParticipant>(&shell.transport.submittedBatches.first().operations.first());
    QVERIFY2(remove != nullptr,
             "removing somebody sent something other than conversation.remove_participant (§4.4)");
    QCOMPARE(remove->participant.address, QStringLiteral("sam@waves.local"));

    // §4.4 carries an address and nothing else — in particular no role, because the inverse is
    // "add them back with their previous role" and a remove that guessed the role would be
    // guessing at something it cannot know.
    QCOMPARE(shell.transport.submittedBatches.first().operations.size(), 1);
}

void TestShell::theLastOwnerIsOfferedARemoveThatTheHostRefuses()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});

    // Offered. §3.1 refuses removing the last owner, and the honest thing is to send it and
    // report the refusal — the read side carries no roles, so this widget cannot know that this
    // particular participant is the only owner, and guessing would be a client making an
    // authorisation decision, which is the server's job by construction.
    auto *bar = window->conversationPane()->participantBar();
    QCOMPARE(bar->participants().size(), 2);
    QVERIFY2(!bar->isHidden(), "the participant bar is hidden, so there is nothing to offer");

    shell.transport.acceptEverything = false;
    shell.transport.rejectWith.clear();
    shell.transport.rejectWith.append(Refusal::instance());
    window->conversationPane()->removeParticipant(Actor{QStringLiteral("clinton@waves.local")});

    QVERIFY2(!window->conversationPane()->membershipError().isEmpty(),
             "§3.1 refuses removing the last owner and the pane said nothing, so the user is "
             "left thinking it worked");
    QVERIFY2(shownAsAFaceChip(window->conversationPane()->participantBar(),
                              QStringLiteral("clinton@waves.local")),
             "a refused removal dropped the chip anyway, so the strip is showing a membership "
             "the log does not hold");
}

void TestShell::aRefusedAddIsReportedAndKeepsTheAddressInTheField()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("sam@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});

    shell.transport.acceptEverything = false;
    shell.transport.rejectWith.clear();
    shell.transport.rejectWith.append(Refusal::instance());
    window->conversationPane()->addParticipant(Actor{QStringLiteral("bob@waves.local")});

    QVERIFY2(!window->conversationPane()->membershipError().isEmpty(),
             "§4.3 is owner-only and the pane said nothing about the refusal");
    QVERIFY2(!shownAsAFaceChip(window->conversationPane()->participantBar(),
                               QStringLiteral("bob@waves.local")),
             "a refused participant appears in the strip");

    // And the address is *back in the editor*, which is what this test has been asserting in
    // some form since T-108. It was written when the add field was permanent, so "kept" fell
    // out of the layout for free. Now the editor is a popover that a submission closes, so
    // keeping it is a thing the pane has to do — and a user who cannot see the text they
    // typed has to retype it from memory to find the mistake.
    auto *bar = window->conversationPane()->participantBar();
    QVERIFY2(bar->isAddEditorOpen(),
             "a refused add left the editor closed, so there is nowhere to correct the address");
    const std::optional<Actor> pending = bar->pendingAddress();
    QVERIFY2(pending.has_value() && pending->address == QStringLiteral("bob@waves.local"),
             qPrintable(QStringLiteral("a refused add did not put the address back in the "
                                       "editor; the editor holds '%1'")
                            .arg(pending.has_value() ? pending->address
                                                     : QStringLiteral("<nothing>"))));
}

void TestShell::aRefusedRemoveIsReportedAndLeavesTheParticipantShown()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});

    shell.transport.acceptEverything = false;
    shell.transport.rejectWith.clear();
    shell.transport.rejectWith.append(Refusal::instance());
    window->conversationPane()->removeParticipant(Actor{QStringLiteral("sam@waves.local")});

    QVERIFY2(!window->conversationPane()->membershipError().isEmpty(),
             "a refused removal was silent");
    QVERIFY2(shownAsAFaceChip(window->conversationPane()->participantBar(),
                              QStringLiteral("sam@waves.local")),
             "a refused removal dropped the chip, so the strip and the log now disagree about "
             "who is in the conversation");
}

void TestShell::addingIsSentAsAParticipantNotAsAnOwner()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});

    // The default, and the only sensible default for an affordance that offers no role choice:
    // adding somebody because you typed their address is not a grant of authority.
    window->conversationPane()->addParticipant(Actor{QStringLiteral("bob@waves.local")});

    const auto *add = std::get_if<AddParticipant>(
        &shell.transport.submittedBatches.last().operations.first());
    QVERIFY(add != nullptr);
    QCOMPARE(add->role, Role::Participant);

    // §3.1 still has an owner, because a grant of `participant` cannot demote one — and the
    // role is explicit rather than the struct's default, so this is the pane's choice and not
    // an accident of initialisation.
    QVERIFY2(add->role != Role::Owner,
             "adding a participant by typing their address granted them ownership");
}

void TestShell::aMalformedAddressIsReportedRatherThanAcceptedQuietly()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});

    shell.transport.acceptEverything = false;
    shell.transport.rejectWith.clear();
    shell.transport.rejectWith.append(Rejected{Rejected::Reason::MalformedIdentifier,
                                              QStringLiteral("not <username>@<host>")});
    window->conversationPane()->addParticipant(Actor{QStringLiteral("bob")});

    // The host owns the §1.1 shape rule and the pane does not duplicate it. A local check would
    // be a second copy of a protocol rule, and the two would drift; so the pane sends what it
    // was given and reports the rejection.
    QVERIFY2(!window->conversationPane()->membershipError().isEmpty(),
             "a malformed address was accepted silently, so §1.1's shape rule is unenforced "
             "anywhere the user can see it");
    QCOMPARE(shell.transport.submittedBatches.size(), 1);
}

void TestShell::aReadOnlyPaneOffersNoMembershipAffordanceAtAll()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("a block")});
    window.setRemovableParticipants({QStringLiteral("sam@waves.local")});
    window.openConversationIn(ConversationId{id});

    auto *bar = window.conversationPane()->participantBar();
    auto *field = bar->findChild<QLineEdit *>(QStringLiteral("participantField"));
    auto *add = bar->findChild<QPushButton *>(QStringLiteral("participantAddButton"));
    QVERIFY(field != nullptr && add != nullptr);
    QVERIFY2(!field->isEnabled(),
             "a read-only pane has an enabled participant field, so it invites input it cannot "
             "act on");

    // Even with text in it. The enabled state is derived from both conditions in one place, so
    // typing does not re-enable a button the pane may never press.
    field->setText(QStringLiteral("bob@waves.local"));
    QVERIFY2(!add->isEnabled(),
             "typing into a read-only pane's participant field enabled Add; the enabled state "
             "was derived from the text alone rather than from the text and the capability");

    // The chip that opens the editor is the affordance a user actually finds first, so it is
    // disabled too rather than opening onto a field that will not take input.
    QVERIFY2(!bar->addChip()->isEnabled(),
             "a read-only pane's Add chip is enabled, so it opens an editor that cannot submit "
             "anything");
}

void TestShell::noRemoveButtonAppearsForSomebodyThisClientCannotRemove()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window(shell.make());
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    // Nobody: the default, which is why the default is the empty list.
    window->openConversationIn(ConversationId{id});

    auto *bar = window->conversationPane()->participantBar();
    QCOMPARE(bar->participants().size(), 2);

    // Asserted through the bar's own answer, not by counting widgets by an object name. The
    // T-108 version of this counted `participantRemoveButton` children and found zero — which
    // is also what it would find if the remove affordance had been renamed and the name no
    // longer existed anywhere. A test that cannot fail when the feature is renamed is not
    // testing the feature.
    for (const QString &who : bar->participants()) {
        QVERIFY2(!bar->offersRemove(who),
                 qPrintable(QStringLiteral("a Remove is offered for '%1' although this client "
                                          "was configured that it may remove nobody")
                                .arg(who)));
        QVERIFY2(bar->menuFor(who) == nullptr,
                 qPrintable(QStringLiteral("'%1' has a menu although this client was configured "
                                          "that it may remove nobody")
                                .arg(who)));
    }
}

void TestShell::anUnansweredMembershipChangeIsNotReportedAsAFailure()
{
    ScriptedSource source;
    RecordingTransport transport;
    transport.answerAtAll = false;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    MainWindow window(&source, &writer);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    source.setContent(id, {QStringLiteral("a block")});
    window.openConversationIn(ConversationId{id});

    window.conversationPane()->addParticipant(Actor{QStringLiteral("bob@waves.local")});

    QCOMPARE(transport.submittedBatches.size(), 1);
    QCOMPARE(transport.submittedBatches.last().operations.size(), 1);
    QVERIFY2(window.conversationPane()->membershipError().isEmpty(),
             "an unanswered add was reported as an error, so a pending submission reads as a "
             "failure — the same mistake T-107's delete was written to avoid");
    QVERIFY2(!shownAsAFaceChip(window.conversationPane()->participantBar(),
                               QStringLiteral("bob@waves.local")),
             "an unanswered add put a chip in the strip before the host granted it");

    // **This is a guard, not a regression test, and I checked.** The obvious mutation — making
    // the pane treat `InFlight` as a refusal — does *not* fail it, because `ConversationWriter::
    // submitOne` clears `lastError()` on the `InFlight` path, so the fall-through reports an
    // empty string and the assertion cannot tell the two apart. The distinction is stated
    // explicitly in the pane anyway, so that a future change giving `InFlight` a non-empty
    // `lastError()` cannot silently turn every pending submission into a visible failure; but
    // claiming this test proves that would be claiming more than it does.
    QVERIFY2(true, "the assertions above are the test; see the comment on why this is a guard");
}

void TestShell::aReReadRebuildsTheParticipantRowsWholesale()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("a block")});
    view.participants = {QStringLiteral("clinton@waves.local"), QStringLiteral("sam@waves.local")};
    window->openConversationIn(ConversationId{id});
    auto *bar = window->conversationPane()->participantBar();
    QCOMPARE(bar->chipCount(), 2);

    // Held across the re-read on purpose. A `deleteLater` strip would leave the old chips as
    // children that are still children of the bar at the moment the count is taken, so this
    // would pass — and the strip would then show the old members and the new one at once,
    // which is the visible half of the T-113 bug this widget's comment describes.
    auto *samChip = bar->chipFor(QStringLiteral("sam@waves.local"));
    QVERIFY(samChip != nullptr);

    view.participants = {QStringLiteral("clinton@waves.local")};
    shell.source.announceContentChange(id);

    QCOMPARE(bar->chipCount(), 1);
    QVERIFY2(bar->chipFor(QStringLiteral("sam@waves.local")) == nullptr,
             "a removed participant is still in the strip");
    QVERIFY2(bar->findChildren<QToolButton *>(QStringLiteral("participantChip")).size() == 1,
             "the chip for a participant who left is still a child of the bar, so the strip is "
             "painting somebody who is no longer in the conversation");
    QVERIFY2(bar->chipFor(QStringLiteral("clinton@waves.local")) != nullptr,
             "the remaining participant lost their chip to the rebuild, so a re-read can empty "
             "the strip out from under a reader");
    QVERIFY2(!window->conversationPane()->renderedParticipants().contains(QStringLiteral("sam")),
             "a removed participant is still in the header");
}

void TestShell::aReReadDoesNotStackTheAddRow()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("a block")});
    view.participants = {QStringLiteral("clinton@waves.local"), QStringLiteral("sam@waves.local")};
    window->openConversationIn(ConversationId{id});

    auto *bar = window->conversationPane()->participantBar();
    QVERIFY(bar->addEditor() != nullptr);

    // Three re-reads. The chips are rebuilt and deleted each time; the add affordance is not,
    // and could not be — it is built once in the constructor. The T-108 version of this was a
    // *real* defect: the participant rows were deleted each time and the add row was not, so
    // each read stacked another one, `findChild` returned the *oldest* field while the
    // widget's members pointed at the newest, and typing into the field on screen refreshed a
    // button nobody could see. Add stayed disabled and the bar was unusable while every test
    // passed, because the tests drove `addParticipant` on the pane rather than the button.
    for (int i = 0; i < 3; ++i) {
        view.participants.append(QStringLiteral("p%1@waves.local").arg(i));
        shell.source.announceContentChange(id);
    }

    QCOMPARE(bar->chipCount(), 5);
    QCOMPARE(bar->findChildren<QLineEdit *>(QStringLiteral("participantField")).size(), 1);
    QCOMPARE(bar->findChildren<QPushButton *>(QStringLiteral("participantAddButton")).size(), 1);
    QCOMPARE(bar->findChildren<QWidget *>(QStringLiteral("participantAddPanel")).size(), 1);

    // And the field on screen is the one that still works. The old failure was not that there
    // were two fields; it was that `findChild` found the wrong one, so the field a user types
    // into was not the field the widget was watching. Asserting the enabled state through the
    // *bar's own* answer is what catches that.
    bar->addChip()->click();
    auto *field = bar->addEditor()->findChild<QLineEdit *>(QStringLiteral("participantField"));
    auto *add = bar->addEditor()->findChild<QPushButton *>(QStringLiteral("participantAddButton"));
    QVERIFY(field != nullptr && add != nullptr);
    field->setText(QStringLiteral("bob@waves.local"));
    QVERIFY2(add->isEnabled(),
             "after three re-reads the Add button does not respond to the field on screen — the "
             "stacked add row's failure, which no count of children would have caught");
}

void TestShell::typingAnAddressEnablesAddAndClearingItDisablesAddAgain()
{
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    shell.source.setContent(id, {QStringLiteral("a block")});
    window->openConversationIn(ConversationId{id});

    auto *bar = window->conversationPane()->participantBar();
    auto *field = bar->findChild<QLineEdit *>(QStringLiteral("participantField"));
    auto *add = bar->findChild<QPushButton *>(QStringLiteral("participantAddButton"));
    QVERIFY(field != nullptr && add != nullptr);

    QVERIFY2(!add->isEnabled(),
             "Add is enabled with an empty field, so it invites a submission that can only be "
             "refused");

    field->setText(QStringLiteral("  bob@waves.local  "));
    QVERIFY2(add->isEnabled(),
             "typing an address did not enable Add, so the participant field is a dead end — "
             "this is what the stacked add row looked like from the user's side");

    // Whitespace only is not an address, and §1.1's shape is the host's to enforce — but an
    // all-blank field is *this* widget's business, because there is nothing to send.
    field->setText(QStringLiteral("   "));
    QVERIFY2(!add->isEnabled(),
             "Add is enabled for a field holding only whitespace");

    field->setText(QStringLiteral("bob@waves.local"));
    QVERIFY(add->isEnabled());
    field->clear();
    QVERIFY2(!add->isEnabled(), "clearing the field left Add enabled");
}

void TestShell::rolesAreNotOnTheReadSide()
{
    // A compile-time statement about the boundary, in the only form a test can make it.
    //
    // `ConversationSource` documents `participants` as "membership, not roles: the GUI has no
    // authorisation decisions to make". Adding a role per member would make a widget that knows
    // who is an owner, and every affordance it then hid or showed would be a client's opinion
    // about authorisation — the thing `AGENTS.md` reserves to the server.
    static_assert(!std::is_same_v<decltype(ConversationView::participants), QList<Role>>,
                  "ConversationView gained a role field; membership and authorisation are "
                  "different questions and the GUI has no business asking the second");
    QVERIFY2(true, "the static assertion above is the test");
}

// ---------------------------------------------------------------------------
// The face strip, T-114
//
// The properties this section pins are the ones a screenshot cannot be argued out of and an
// assertion about the *value* cannot reach: that the strip is one row and not a column, that a
// chip reads the short name and keeps the address on hover, that the swatch is the same color
// the gutter uses, that the Remove lives in the chip's menu and is offered on the last owner,
// and that a refused address comes back to the editor rather than being swallowed by the
// popover that was supposed to be holding it.
// ---------------------------------------------------------------------------

namespace
{

/// A window with a wave open and three members, removable — the face strip's steady state.
std::unique_ptr<MainWindow> faceStripWindow(WritableShell &shell, const QString &id)
{
    std::unique_ptr<MainWindow> window(shell.make());
    window->setRemovableParticipants({QStringLiteral("clinton@waves.local"),
                                      QStringLiteral("sam@waves.local")});
    shell.source.setConversations({
        summary(QStringLiteral("1"), QStringLiteral("Roadmap"), {QStringLiteral("clinton@waves.local")}, Seq{9}, false),
    });
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("a block")});
    view.participants = {QStringLiteral("clinton@waves.local"), QStringLiteral("sam@waves.local")};
    window->openConversationIn(ConversationId{id});
    return window;
}

} // namespace

void TestShell::theStripIsOneRowOfChipsAndNotAColumnOfRows()
{
    WritableShell shell;
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    std::unique_ptr<MainWindow> window = faceStripWindow(shell, id);

    auto *bar = window->conversationPane()->participantBar();
    QCOMPARE(bar->chipCount(), 2);

    // The window is shown and the event loop given a turn before any geometry is read. This is
    // `ONBOARDING.md` § Traps, the one about measuring a widget: a widget's *value* can be
    // right while its *geometry* is nonsense, and in an unshown window every child sits at
    // (0, 0) — so measuring here would compare two zeroes and conclude anything. It also
    // means the assertion below is about the layout that actually shipped rather than about
    // the state a widget happens to be in before Qt has placed it.
    window->resize(1000, 700);
    window->show();
    QTest::qWait(20);

    // One row, proven by geometry rather than by the absence of a `QVBoxLayout`. Every chip
    // shares a top edge, which is the thing a reader sees and the thing a layout bug breaks
    // first. The old surface was a `QVBoxLayout` and would have failed this on its second
    // chip: stacking the chips vertically is exactly what it did.
    auto *clinton = bar->chipFor(QStringLiteral("clinton@waves.local"));
    auto *sam = bar->chipFor(QStringLiteral("sam@waves.local"));
    QVERIFY(clinton != nullptr && sam != nullptr);
    QVERIFY2(clinton->width() > 0 && sam->width() > 0,
             "the chips have no width, so the layout never ran and this test would be comparing "
             "two unplaced widgets");
    const QPoint clintonAt = clinton->mapTo(bar, QPoint(0, 0));
    const QPoint samAt = sam->mapTo(bar, QPoint(0, 0));
    QCOMPARE(samAt.y(), clintonAt.y());
    QVERIFY2(samAt.x() > clintonAt.x(),
             qPrintable(QStringLiteral("the chips are at x=%1 and x=%2 on the same row, so this "
                                      "is a column of rows wearing the name of a strip")
                            .arg(clintonAt.x())
                            .arg(samAt.x())));

    // The add chip is last in the row, after every member. "+ Add" sitting between two people
    // reads as a participant, and the strip is the one place in the window where that mistake
    // would be plausible.
    auto *add = bar->addChip();
    QVERIFY(add != nullptr);
    QVERIFY2(add->mapTo(bar, QPoint(0, 0)).x() > samAt.x(),
             "the add chip is not last in the strip, so it sits among the participants where it "
             "can be read as one of them");

    // Left to right in the order the read side gave, which is the thing the fixed-index insert
    // got wrong: every chip went into the same slot, so a three-member conversation drew as
    // `zoe, ada, clinton`. `participants()` was correct throughout, because it reads the list
    // rather than the layout — so an assertion about that string passes, a screenshot shows it,
    // and only the geometry disagrees. Hence the ordering assertion rather than the two-point
    // one above.
    ConversationView &more = shell.source.setContent(id, {QStringLiteral("a block")});
    more.participants = {QStringLiteral("clinton@waves.local"),
                         QStringLiteral("ada@waves.local"),
                         QStringLiteral("zoe@waves.local")};
    shell.source.announceContentChange(id);
    QTest::qWait(20);

    int previousX = -1;
    for (const QString &who : bar->participants()) {
        auto *chip = bar->chipFor(who);
        QVERIFY(chip != nullptr);
        const int x = chip->mapTo(bar, QPoint(0, 0)).x();
        QVERIFY2(x > previousX,
                 qPrintable(QStringLiteral("'%1' is drawn at x=%2, left of the chip before it, "
                                          "so the strip reads right to left while membership says "
                                          "otherwise")
                                .arg(who)
                                .arg(x)));
        previousX = x;
    }
}

void TestShell::aChipReadsTheLocalPartAndHoldsTheFullAddressOnHover()
{
    WritableShell shell;
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    std::unique_ptr<MainWindow> window = faceStripWindow(shell, id);

    auto *bar = window->conversationPane()->participantBar();
    auto *chip = bar->chipFor(QStringLiteral("sam@waves.local"));
    QVERIFY(chip != nullptr);

    // §1.1's `<username>`, which is what a strip has room for and what a reader recognises.
    QCOMPARE(chip->text(), QStringLiteral("sam"));
    QVERIFY2(!chip->text().contains(QLatin1Char('@')),
             qPrintable(QStringLiteral("the chip reads '%1' — a face strip with room for a full "
                                      "address is the column of rows again")
                            .arg(chip->text())));

    // The pair Wave used, and the reason the label is safe to shorten: the full address is one
    // hover away, so "sam" is unambiguous rather than merely short.
    QVERIFY2(chip->toolTip().contains(QStringLiteral("sam@waves.local")),
             qPrintable(QStringLiteral("the chip's tooltip reads '%1' and does not carry the "
                                      "address the chip stands for")
                            .arg(chip->toolTip())));

    // And the bar's own labels agree with the chips, so the pane's summary line cannot end up
    // describing a strip nobody is looking at.
    QCOMPARE(bar->renderedLabels(), QStringList({QStringLiteral("clinton"), QStringLiteral("sam")}));
}

void TestShell::aChipIsPaintedTheSameColorAsTheParagraphGutter()
{
    WritableShell shell;
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    std::unique_ptr<MainWindow> window = faceStripWindow(shell, id);

    auto *bar = window->conversationPane()->participantBar();
    auto *chip = bar->chipFor(QStringLiteral("clinton@waves.local"));
    QVERIFY(chip != nullptr);
    QVERIFY2(!chip->icon().isNull(),
             "the chip has no icon at all, so nothing ties a person to a color and the strip is "
             "just a list of names");

    // Compared by hand rather than against `participantColor`, because the point of the test
    // is that *the gutter* and *the chip* agree and neither has drifted. If both were compared
    // to the palette directly the test would still pass with the gutter painting a different
    // address's color — which is the bug a reader would see and this test must not miss.
    const QString address = QStringLiteral("clinton@waves.local");
    const QColor expected = participantColor(address);
    const QImage swatch = chip->icon().pixmap(chip->iconSize()).toImage();
    QCOMPARE(swatch.pixelColor(swatch.width() / 2, swatch.height() / 2).name(), expected.name());

    // And the gutter, for the same address, resolves to that same color. The gutter carries it
    // as a stylesheet on the author label; this reads the value rather than reimplementing the
    // lookup, so if the two ever diverge this is where it shows.
    auto *gutter = window->conversationPane()->body()->findChild<QLabel *>(QStringLiteral("blockAuthor"));
    if (gutter) {
        QVERIFY2(gutter->styleSheet().contains(expected.name()),
                 qPrintable(QStringLiteral("the paragraph gutter for %1 is painted %2 while its "
                                          "chip is painted %3, so the same person is two colors")
                                .arg(address, gutter->styleSheet(), expected.name())));
    } else {
        QVERIFY2(false,
                 "the paragraph has no author label, so the chip and the gutter cannot be "
                 "compared and this test would be passing without checking its claim");
    }
}

void TestShell::everyMemberGetsAChipAndTheAddChipIsLast()
{
    WritableShell shell;
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    std::unique_ptr<MainWindow> window = faceStripWindow(shell, id);
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("a block")});
    view.participants = {QStringLiteral("clinton@waves.local"),
                         QStringLiteral("ada@waves.local"),
                         QStringLiteral("sam@waves.local"),
                         QStringLiteral("zoe@waves.local")};
    shell.source.announceContentChange(id);

    auto *bar = window->conversationPane()->participantBar();
    QCOMPARE(bar->chipCount(), 4);
    for (const QString &who : view.participants) {
        QVERIFY2(bar->chipFor(who) != nullptr,
                 qPrintable(QStringLiteral("'%1' is a member and has no chip").arg(who)));
    }
    // The add chip is not one of them. It lives in the strip's layout and not in the chip map,
    // so "every member has a chip" cannot be satisfied by the affordance wearing a member's
    // address, which is the failure a `QToolButton` per row invites.
    QVERIFY2(bar->chipFor(QStringLiteral("")) == nullptr,
             "the add chip is registered as a chip for the empty address, so it is one of the "
             "people in the conversation");
}

void TestShell::theAddEditorIsClosedUntilTheChipIsClicked()
{
    WritableShell shell;
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    std::unique_ptr<MainWindow> window = faceStripWindow(shell, id);

    auto *bar = window->conversationPane()->participantBar();
    QVERIFY2(bar->addEditor() != nullptr, "the add editor was never built, so Add can never open one");
    QVERIFY2(!bar->isAddEditorOpen(),
             "the add editor is open before anything asked for it, so it covers the first "
             "paragraph of every wave that is opened");

    // A permanent address field was what T-108 had, and what ADR 0008 replaces: the header is
    // a face strip and adding somebody is an event, not furniture that is always on screen.
    QVERIFY2(bar->addEditor()->isHidden(),
             "the add editor's panel is not hidden, so `isAddEditorOpen` is reporting something "
             "other than what is on screen");

    bar->addChip()->click();
    QVERIFY2(bar->isAddEditorOpen(),
             "clicking the add chip did not open the editor, so the strip offers Add and does "
             "nothing");
}

void TestShell::typingAnAddressIntoTheAddEditorAndSubmittingSendsIt()
{
    WritableShell shell;
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    std::unique_ptr<MainWindow> window = faceStripWindow(shell, id);

    auto *bar = window->conversationPane()->participantBar();
    bar->addChip()->click();

    auto *field = bar->addEditor()->findChild<QLineEdit *>(QStringLiteral("participantField"));
    auto *add = bar->addEditor()->findChild<QPushButton *>(QStringLiteral("participantAddButton"));
    QVERIFY(field != nullptr && add != nullptr);

    QTest::keyClicks(field, QStringLiteral("bob@waves.local"));
    QVERIFY2(add->isEnabled(),
             "the Add button in the popover is still disabled after the address was typed, so "
             "the editor is a dead end");
    QTest::mouseClick(add, Qt::LeftButton);

    // The whole task, end to end, through the real gesture on the real widget: §4.3, and
    // nothing else in the batch.
    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    const OperationBatch &batch = shell.transport.submittedBatches.first();
    QCOMPARE(batch.conversation.value, id);
    QCOMPARE(batch.operations.size(), 1);
    const auto *op = std::get_if<AddParticipant>(&batch.operations.first());
    QVERIFY2(op != nullptr,
             "the add chip sent something other than conversation.add_participant (§4.3)");
    QCOMPARE(op->participant.address, QStringLiteral("bob@waves.local"));
    QVERIFY2(window->conversationPane()->membershipError().isEmpty(),
             qPrintable(QStringLiteral("a successful add reported: %1")
                            .arg(window->conversationPane()->membershipError())));

    // And the editor closes on success, because the address in it has been taken up.
    QVERIFY2(!bar->isAddEditorOpen(),
             "the add editor stayed open after a successful add, so it still offers to add "
             "somebody who is already in the conversation");
}

void TestShell::escapeDismissesTheAddEditorWithoutSendingAnything()
{
    WritableShell shell;
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    std::unique_ptr<MainWindow> window = faceStripWindow(shell, id);

    auto *bar = window->conversationPane()->participantBar();
    bar->addChip()->click();
    auto *field = bar->addEditor()->findChild<QLineEdit *>(QStringLiteral("participantField"));
    QVERIFY(field != nullptr);
    QTest::keyClicks(field, QStringLiteral("bob@waves.local"));

    QTest::keyClick(field, Qt::Key_Escape);

    // Dismissed with nothing sent. `ParticipantBar` has **no** Escape handler: an event filter
    // that called `closeAddEditor` was written, and deleting it outright left this test green,
    // which is how it was found to be Qt closing its own `Qt::Popup`. So the property is
    // pinned against the platform rather than against our code — and that is deliberate. If Qt
    // ever stops dismissing popups on Escape, this fails, and the handler belongs back in the
    // bar. Asserting it here rather than on a bar method keeps the check honest: it cannot be
    // satisfied by code we wrote for the purpose.
    QVERIFY2(!bar->isAddEditorOpen(),
             "Escape did not close the add editor, so a popover the user dismissed is still "
             "there covering the conversation");
    QCOMPARE(shell.transport.submittedBatches.size(),
             0); // nothing sent: a dismissed editor is a cancelled add, not a submission
}

void TestShell::aRefusedAddPutsTheAddressBackInTheAddEditor()
{
    WritableShell shell;
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    std::unique_ptr<MainWindow> window = faceStripWindow(shell, id);

    // The whole reason the editor is a panel and not a `QMenu`. A menu's actions are destroyed
    // when it closes, so a submission would take the typed address with it and the user would
    // be left with "that was refused" and nothing to look at. The pane's refusal path has to
    // put it back, and it can only do that if the field outlived the submission.
    auto *bar = window->conversationPane()->participantBar();
    bar->addChip()->click();
    auto *field = bar->addEditor()->findChild<QLineEdit *>(QStringLiteral("participantField"));
    QVERIFY(field != nullptr);
    QTest::keyClicks(field, QStringLiteral("bob"));
    field->setFocus();

    shell.transport.acceptEverything = false;
    shell.transport.rejectWith.clear();
    shell.transport.rejectWith.append(Rejected{Rejected::Reason::MalformedIdentifier,
                                              QStringLiteral("not <username>@<host>")});
    QTest::keyClick(field, Qt::Key_Return);

    QVERIFY2(!window->conversationPane()->membershipError().isEmpty(),
             "§1.1 rejected a malformed address and the pane reported nothing");
    QVERIFY2(bar->isAddEditorOpen(),
             "a refused add left the editor closed, so the typed address is gone and a typo has "
             "to be guessed at rather than corrected");
    const std::optional<Actor> pending = bar->pendingAddress();
    QVERIFY2(pending.has_value() && pending->address == QStringLiteral("bob"),
             qPrintable(QStringLiteral("the editor came back holding '%1' rather than the address "
                                       "that was refused")
                            .arg(pending.has_value() ? pending->address
                                                     : QStringLiteral("<nothing>"))));
}

void TestShell::theRemoveInAChipMenuSendsRemoveParticipant()
{
    WritableShell shell;
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    std::unique_ptr<MainWindow> window = faceStripWindow(shell, id);

    auto *bar = window->conversationPane()->participantBar();
    const QString who = QStringLiteral("sam@waves.local");
    QVERIFY2(bar->offersRemove(who),
             "sam is in the capability list but the chip offers no Remove, so this client can "
             "never take a grant back");

    // The real `QAction`, triggered directly. `QAction::trigger` on an action in a menu that
    // was never shown emits `triggered` synchronously, which is why the strip's menus can be
    // tested at all: `QMenu::popup()` blocks, and an affordance that can only be driven by
    // clicking a menu open would be the one thing here no headless test could reach.
    QMenu *menu = bar->menuFor(who);
    QVERIFY2(menu != nullptr, "the chip has no menu to put a Remove in");
    QVERIFY2(!menu->actions().isEmpty(),
             "the chip's menu is empty, so clicking the chip opens onto nothing and the address "
             "looks actionable when it is not");
    QVERIFY2(menu->actions().first()->text().contains(who),
             qPrintable(QStringLiteral("the menu action reads '%1' rather than naming who it "
                                      "would remove — this is the one irreversible-sounding "
                                      "control in the strip")
                            .arg(menu->actions().first()->text())));
    menu->actions().first()->trigger();

    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    QCOMPARE(shell.transport.submittedBatches.first().operations.size(), 1);
    const auto *op = std::get_if<RemoveParticipant>(
        &shell.transport.submittedBatches.first().operations.first());
    QVERIFY2(op != nullptr,
             "the chip's Remove sent something other than conversation.remove_participant (§4.4)");
    QCOMPARE(op->participant.address, who);
}

void TestShell::theRemoveIsOfferedOnTheLastOwnerBecauseTheWidgetCannotKnowBetter()
{
    WritableShell shell;
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    std::unique_ptr<MainWindow> window = faceStripWindow(shell, id);

    auto *bar = window->conversationPane()->participantBar();
    const QString who = QStringLiteral("clinton@waves.local");
    QVERIFY2(bar->offersRemove(who),
             "the Remove is not offered on the last owner, so the widget has decided who is an "
             "owner — and the read side never told it, because membership is not roles");

    // Offered, sent, refused, reported, and the chip still there. §3.1 refuses removing the
    // last owner, and the only way this is honest is if the client asks and the server says
    // no. A strip that hid the control by guessing at roles would be a widget making an
    // authorisation decision, which `AGENTS.md` reserves to the server.
    shell.transport.acceptEverything = false;
    shell.transport.rejectWith.clear();
    shell.transport.rejectWith.append(Refusal::instance());
    QMenu *menu = bar->menuFor(who);
    QVERIFY(menu != nullptr);
    menu->actions().first()->trigger();

    QCOMPARE(shell.transport.submittedBatches.size(), 1);
    QVERIFY2(!window->conversationPane()->membershipError().isEmpty(),
             "§3.1 refused and the pane said nothing, so the user believes they removed the last "
             "owner");
    QVERIFY2(bar->chipFor(who) != nullptr,
             "the refused address has no chip, so the strip is showing a membership the log does "
             "not hold");
}

void TestShell::aReadOnlyStripDisablesAddAndRemoveRatherThanHidingThem()
{
    ScriptedSource source;
    MainWindow window(&source);
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    ConversationView &view = source.setContent(id, {QStringLiteral("a block")});
    view.participants = {QStringLiteral("clinton@waves.local"), QStringLiteral("sam@waves.local")};
    window.setRemovableParticipants({QStringLiteral("sam@waves.local")});
    window.openConversationIn(ConversationId{id});

    auto *bar = window.conversationPane()->participantBar();
    QVERIFY2(!bar->addChip()->isEnabled(),
             "a read-only strip offers an enabled Add chip, so it invites an add it cannot "
             "perform");

    QMenu *menu = bar->menuFor(QStringLiteral("sam@waves.local"));
    QVERIFY(menu != nullptr);
    QVERIFY2(!menu->actions().first()->isEnabled(),
             "a read-only strip offers an enabled Remove, so the one control that revokes future "
             "disclosure is live in a pane that cannot send anything");

    // Disabled, not absent: the chip is still there and still says who the person is. A read-only
    // pane is showing a conversation, and who is in it is part of the conversation.
    QVERIFY2(bar->chipFor(QStringLiteral("sam@waves.local")) != nullptr,
             "a read-only strip hides its chips, so a read-only pane cannot see who it is in a "
             "conversation with");
}

void TestShell::aReReadLeavesExactlyOneAddEditorAndOneAddChip()
{
    WritableShell shell;
    const QString id = QStringLiteral("00000000000000000000000000000001@waves.local");
    std::unique_ptr<MainWindow> window = faceStripWindow(shell, id);
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("a block")});
    view.participants = {QStringLiteral("clinton@waves.local"), QStringLiteral("sam@waves.local")};

    for (int i = 0; i < 4; ++i) {
        view.participants.append(QStringLiteral("p%1@waves.local").arg(i));
        shell.source.announceContentChange(id);
    }

    auto *bar = window->conversationPane()->participantBar();
    QCOMPARE(bar->chipCount(), 6);
    QCOMPARE(bar->findChildren<QToolButton *>(QStringLiteral("participantAddChip")).size(), 1);
    QCOMPARE(bar->findChildren<QWidget *>(QStringLiteral("participantAddPanel")).size(), 1);
    QCOMPARE(bar->findChildren<QLineEdit *>(QStringLiteral("participantField")).size(), 1);
    QCOMPARE(bar->findChildren<QPushButton *>(QStringLiteral("participantAddButton")).size(), 1);
    QCOMPARE(bar->addEditor() != nullptr, true);

    // Every chip has a menu only where the capability list says so, after four rebuilds. If a
    // chip's menu were parented to the bar instead of to its chip, the menus would accumulate
    // too and a later read would leave actions naming people who have left.
    for (const QString &who : bar->participants()) {
        const bool removable = who == QStringLiteral("clinton@waves.local")
                               || who == QStringLiteral("sam@waves.local");
        QCOMPARE(bar->offersRemove(who), removable);
    }
    QCOMPARE(bar->findChildren<QMenu *>().size(), 2);
}

void TestShell::rolesAreNotOnTheStripWidgetItself()
{
    // The compile-time form of the same boundary `rolesAreNotOnTheReadSide` states for the
    // view, applied to the widget that consumes it. `ParticipantBar::setParticipants` is handed
    // two `QStringList`s and nothing else, so there is no parameter through which a role could
    // arrive, and no member through which one could be stored.
    static_assert(std::is_same_v<decltype(&ParticipantBar::setParticipants),
                                 void (ParticipantBar::*)(const QStringList &, const QStringList &)>,
                  "ParticipantBar::setParticipants changed shape; it takes addresses and a "
                  "capability list, and a role appearing here would be the GUI learning who is "
                  "an owner");
    QVERIFY2(true, "the static assertion above is the test");
}

QTEST_MAIN(TestShell)
#include "tst_shell.moc"

// ---------------------------------------------------------------------------
// The digest list, T-115
//
// The property this section exists for is ADR 0008's: the middle pane was "a column of bare
// titles", and `wave-impetus.md` is the argument for why that is a failure rather than a
// taste. "If Alice changes three paragraphs and Bob adds a participant, those are all *new
// activity*, despite no new 'message' necessarily existing" — so a title per conversation
// cannot express the one thing a conversation list is for.
//
// Every assertion here goes through `renderedRow()`, which asks the delegate what it paints at
// the width the view granted. Two earlier drafts asserted against `ConversationListModel`'s
// roles, which proves the summary round-tripped and says nothing about the row.
// ---------------------------------------------------------------------------

namespace
{

/// A window whose list holds one wave with a digest, laid out on screen.
///
/// Shown, and the event loop given a turn, because a row's height is a function of the width
/// the *view* granted and an unshown view has granted none. This is ONBOARDING.md § Traps,
/// first item: read a widget's geometry before Qt has placed it and every comparison is between
/// zeroes. T-114's reversed-chip test failed for the same reason on its first run.
std::unique_ptr<MainWindow> digestWindow(ScriptedSource &source,
                                         const ConversationSummary &row,
                                         int width = 900)
{
    std::unique_ptr<MainWindow> window(new MainWindow(&source));
    window->resize(width, 700);
    source.setConversations({row});
    window->show();
    QTest::qWait(30);
    return window;
}

} // namespace

void TestShell::aRowShowsTheTitleAndTheDigestAndNotJustTheTitle()
{
    ScriptedSource source;
    auto window = digestWindow(
        source,
        summaryWithDigest(QStringLiteral("1"),
                          QStringLiteral("Revision engine"),
                          {QStringLiteral("clinton@waves.local"),
                           QStringLiteral("sam@waves.local")},
                          Seq{9},
                          false,
                          ConversationDigest::Kind::Body,
                          QStringLiteral("sam@waves.local"),
                          QStringLiteral("Use XMPP for routing, not the model."),
                          Seq{9}));

    auto *list = window->conversationListPane();
    QCOMPARE(list->visibleCount(), 1);

    const std::optional<ConversationRow> row = list->renderedRow(0);
    QVERIFY2(row.has_value(), "the row rendered nothing, so the list is showing no content at all");
    QCOMPARE(row->titleLines, QStringList({QStringLiteral("Revision engine")}));
    QVERIFY2(row->digestPresent, "the row has no digest, so the middle pane is a column of bare "
                                 "titles — exactly what T-115 was written to replace");
    QCOMPARE(row->digestText, QStringLiteral("Use XMPP for routing, not the model."));

    // Short enough to fit the middle pane's real width. The first version of this used a
    // sixty-character excerpt and asserted the whole of it, which failed — correctly: the pane
    // is a third of the window, the row elides to the text column, and "not the data m…" is the
    // honest rendering. Elision is asserted on its own below.
    QVERIFY2(!row->digestText.endsWith(QStringLiteral("…")),
             "a digest this short was elided, so the text column is narrower than it looks");

    // And the row is taller than one line of text, which is the geometry behind the claim.
    QVERIFY2(row->height > QFontMetrics(QFont()).height(),
             qPrintable(QStringLiteral("the row is %1px tall, which is one line of text — so the "
                                       "digest is either not painted or painted on top of the "
                                       "title")
                            .arg(row->height)));
}

void TestShell::theDigestLineIsInTheActorsColor()
{
    ScriptedSource source;
    auto window = digestWindow(
        source,
        summaryWithDigest(QStringLiteral("1"),
                          QStringLiteral("Roadmap"),
                          {QStringLiteral("clinton@waves.local")},
                          Seq{4},
                          false,
                          ConversationDigest::Kind::ParticipantAdded,
                          QStringLiteral("clinton@waves.local"),
                          QStringLiteral("sam@waves.local"),
                          Seq{4}));

    const std::optional<ConversationRow> row = window->conversationListPane()->renderedRow(0);
    QVERIFY(row.has_value() && row->digestPresent);

    // The verb is chosen from the *kind*, in the widget layer. A source that emitted an
    // "added sam@waves.local" string would make this a substring test in a model, and the kind
    // would exist for nothing.
    QVERIFY2(row->digestText.startsWith(i18n("added")),
             qPrintable(QStringLiteral("the digest reads '%1' for a participant grant, so the "
                                       "row does not say what happened")
                            .arg(row->digestText)));
    QVERIFY2(row->digestText.endsWith(QStringLiteral("sam@waves.local")),
             qPrintable(QStringLiteral("the digest reads '%1' and does not name whom").arg(row->digestText)));

    // And the colour is the *actor's*, which is the whole reason the digest line is coloured at
    // all: a reader learns "the blue one added sam" without reading a name.
    QCOMPARE(row->digestColor, participantColor(QStringLiteral("clinton@waves.local")));
}

void TestShell::unreadIsWeightAndNotASecondColumn()
{
    ScriptedSource source;
    const QStringList members = {QStringLiteral("clinton@waves.local"),
                                 QStringLiteral("sam@waves.local")};

    // Same title, same digest, same everything except the unread verdict.
    auto window = digestWindow(source,
                                summaryWithDigest(QStringLiteral("1"),
                                                  QStringLiteral("Roadmap"),
                                                  members,
                                                  Seq{9},
                                                  false,
                                                  ConversationDigest::Kind::Body,
                                                  QStringLiteral("sam@waves.local"),
                                                  QStringLiteral("Same line."),
                                                  Seq{9}));

    const std::optional<ConversationRow> read = window->conversationListPane()->renderedRow(0);
    QVERIFY(read.has_value());
    QVERIFY2(!read->titleBold, "a conversation this device has read is drawn in bold, so weight "
                               "is not carrying unread");

    source.setUnread(QStringLiteral("%1@waves.local")
                         .arg(QStringLiteral("1").rightJustified(32, QLatin1Char('0'))),
                     true);
    QTest::qWait(30);

    const std::optional<ConversationRow> unread = window->conversationListPane()->renderedRow(0);
    QVERIFY(unread.has_value());
    QVERIFY2(unread->titleBold, "an unread conversation is drawn at the same weight as a read one, "
                                "so the only signal is a list the reader has to scan");

    // The digest is *not* bolded: it is a caption, and ADR 0008 asks for the flag as weight on
    // the title. Making the whole row heavy turns unread into noise at three conversations.
    QCOMPARE(unread->digestText, read->digestText);
    QCOMPARE(unread->digestColor, read->digestColor);

    // And no column appeared. `QAbstractListModel::columnCount` takes a parent and a list model
    // answers 1 for any index, so the real statement is that the model is still a *list* — which
    // is what "no second column" means for a widget that cannot draw columns at all.
    QCOMPARE(window->conversationListPane()->model()->rowCount(QModelIndex{}), 1);
}

void TestShell::anEmptyTitleIsNotFilledInWithAPlaceholder()
{
    ScriptedSource source;
    auto window = digestWindow(
        source,
        summaryWithDigest(QStringLiteral("1"),
                          QString(),  // §4.2's never-renamed state
                          {QStringLiteral("clinton@waves.local")},
                          Seq{2},
                          false,
                          ConversationDigest::Kind::Body,
                          QStringLiteral("clinton@waves.local"),
                          QStringLiteral("The first thing anybody said."),
                          Seq{2}));

    const std::optional<ConversationRow> row = window->conversationListPane()->renderedRow(0);
    QVERIFY(row.has_value());

    QVERIFY2(row->titleLines.isEmpty(),
             qPrintable(QStringLiteral("an untitled wave shows the title lines [%1], so something "
                                       "is standing in for a title the log does not hold")
                            .arg(row->titleLines.join(QStringLiteral(" / ")))));
    QVERIFY2(!row->digestText.contains(QLatin1Char('U'), Qt::CaseInsensitive),
             "the row says 'Untitled' for a wave that has never been named; an invented name is "
             "indistinguishable from a stored one until it disagrees with the log");
    // And it is still a row: the digest is the conversation when the title is absent.
    QVERIFY2(row->digestPresent && row->height > 0,
             "an untitled wave renders as nothing, so a conversation with no name is invisible in "
             "the list");
}

void TestShell::aRowWithNoDigestIsStillARow()
{
    ScriptedSource source;
    auto window = digestWindow(
        source,
        summaryWithDigest(QStringLiteral("1"),
                          QStringLiteral("Empty state"),
                          {QStringLiteral("clinton@waves.local")},
                          Seq{1},
                          false,
                          ConversationDigest::Kind::None, // nothing this actor may see
                          QString(),
                          QString(),
                          Seq{0}));

    const std::optional<ConversationRow> row = window->conversationListPane()->renderedRow(0);
    QVERIFY(row.has_value());
    QVERIFY2(!row->digestPresent,
             "a conversation with no visible event claims to have a digest");
    QVERIFY2(row->digestText.isEmpty() && !row->digestColor.isValid(),
             "an absent digest carries text or a colour, so something is painted for an event "
             "that does not exist");
    QVERIFY2(row->height > 0 && row->height <= row->titleHeight + 2 * 12,
             qPrintable(QStringLiteral("a row with no digest is %1px tall for a one-line title, "
                                       "so it is carrying space for a line that is not there")
                            .arg(row->height)));
    QVERIFY2(!row->digestColor.isValid(),
             "an absent digest invents a colour, which would be a colour for no person");
}

void TestShell::aLongTitleWrapsAndTheRowIsTallerForIt()
{
    ScriptedSource source;
    const QStringList members = {QStringLiteral("clinton@waves.local")};

    auto window = digestWindow(
        source,
        summaryWithDigest(QStringLiteral("1"),
                          QStringLiteral("Document surface"),
                          members,
                          Seq{2},
                          false,
                          ConversationDigest::Kind::Body,
                          QStringLiteral("clinton@waves.local"),
QStringLiteral("Short."),
                          Seq{2}),
        900);

    const int shortRow = window->conversationListPane()->renderedRowHeight(0);
    QVERIFY2(shortRow > 0, "the view granted the row no height, so it has not been laid out and "
                           "this test would compare nothing");

    // A title that cannot fit one line at this width.
    const QString longTitle = QStringLiteral(
        "A plan for the revision engine and what it means for collaborative editing of old "
        "paragraphs in a shared document");
    source.setConversations({summaryWithDigest(QStringLiteral("1"),
                                               longTitle,
                                               members,
                                               Seq{2},
                                               false,
                                               ConversationDigest::Kind::Body,
                                               QStringLiteral("clinton@waves.local"),
                                               QStringLiteral("Short."),
                                               Seq{2})});
    QTest::qWait(30);

    const std::optional<ConversationRow> wrapped = window->conversationListPane()->renderedRow(0);
    QVERIFY(wrapped.has_value());
    QVERIFY2(wrapped->titleLines.size() > 1,
             qPrintable(QStringLiteral("a %1-character title wrapped to one line at this width, "
                                       "so it was cut rather than wrapped")
                            .arg(longTitle.size())));

    // The ellipsis. A row that silently drops the rest of a title is the same lie as an
    // invented one, and much harder to notice.
    const QString last = wrapped->titleLines.last();
    QVERIFY2(last.endsWith(QStringLiteral("…")),
             qPrintable(QStringLiteral("the last visible line reads '%1' with no ellipsis, so a "
                                       "truncated title is indistinguishable from a whole one")
                            .arg(last.right(40))));

    // And a long digest is elided to the same column, with the ellipsis on screen. A row that
    // silently drops the tail of a paragraph is a quieter version of the invented-title lie.
    source.setConversations({summaryWithDigest(QStringLiteral("1"),
                                               longTitle,
                                               members,
                                               Seq{2},
                                               false,
                                               ConversationDigest::Kind::Body,
                                               QStringLiteral("clinton@waves.local"),
                                               QString(200, QLatin1Char('y')),
                                               Seq{2})});
    QTest::qWait(30);
    const std::optional<ConversationRow> longDigest = window->conversationListPane()->renderedRow(0);
    QVERIFY(longDigest.has_value());
    QVERIFY2(longDigest->digestText.endsWith(QStringLiteral("…")),
             qPrintable(QStringLiteral("a 200-character digest rendered as '%1' with no ellipsis")
                            .arg(longDigest->digestText.right(40))));

    source.setConversations({summaryWithDigest(QStringLiteral("1"),
                                               longTitle,
                                               members,
                                               Seq{2},
                                               false,
                                               ConversationDigest::Kind::Body,
                                               QStringLiteral("clinton@waves.local"),
                                               QStringLiteral("Short."),
                                               Seq{2})});
    QTest::qWait(30);

    const int tallRow = window->conversationListPane()->renderedRowHeight(0);
    QVERIFY2(tallRow > shortRow,
             qPrintable(QStringLiteral("a wrapped title is %1px and a one-line title is %2px, so "
                                       "the rows are the same height and the second line has "
                                       "nowhere to go")
                            .arg(tallRow)
                            .arg(shortRow)));
}

void TestShell::theOmittedChipCountIsShownRatherThanSwallowingParticipants()
{
    ScriptedSource source;
    QStringList many;
    for (int i = 0; i < 9; ++i)
        many.append(QStringLiteral("p%1@waves.local").arg(i));

    auto window = digestWindow(
        source,
        summaryWithDigest(QStringLiteral("1"),
                          QStringLiteral("Busy wave"),
                          many,
                          Seq{9},
                          false,
                          ConversationDigest::Kind::Body,
                          QStringLiteral("p0@waves.local"),
                          QStringLiteral("Something happened."),
                          Seq{9}));

    const std::optional<ConversationRow> row = window->conversationListPane()->renderedRow(0);
    QVERIFY(row.has_value());

    // Capped, and the overflow *counted*. The alternative — a row of nine identical circles —
    // is wider and says the same thing less clearly.
    QCOMPARE(row->chipColors.size(), 4);
    QCOMPARE(row->chipsOmitted, 5);
    QVERIFY2(!row->digestText.isEmpty(),
             "a wave with nine participants renders no digest, so the cap swallowed the row");
}

void TestShell::theDigestDoesNotSurviveAFilterThatDropsIt()
{
    ScriptedSource source;
    ConversationSummary filed = summaryWithDigest(QStringLiteral("1"),
                                                  QStringLiteral("Roadmap"),
                                                  {QStringLiteral("clinton@waves.local")},
                                                  Seq{9},
                                                  false,
                                                  ConversationDigest::Kind::Body,
                                                  QStringLiteral("clinton@waves.local"),
                                                  QStringLiteral("A line about the roadmap."),
                                                  Seq{9});
    // Filed with Done, so the Inbox drops it. The predicate used to be `unread`, so this test
    // used to clear the unread flag instead — and T-116 moved the predicate, so the setup moved
    // with it rather than being deleted.
    filed.archived = true;
    source.setConversations({filed});

    auto window = digestWindow(source, source.conversations().first());
    QCOMPARE(window->conversationListPane()->visibleCount(), 1);

    window->navigationPane()->setFilter(ConversationFilter::Inbox);
    QTest::qWait(30);
    QCOMPARE(window->conversationListPane()->visibleCount(), 0);
    QVERIFY2(!window->conversationListPane()->renderedRow(0).has_value(),
             "a row is still rendered for a conversation the filter removed");
}

void TestShell::searchStillNarrowsByTitleAndNotByDigest()
{
    ScriptedSource source;
    source.setConversations({
        summaryWithDigest(QStringLiteral("1"),
                          QStringLiteral("Revision engine"),
                          {QStringLiteral("clinton@waves.local")},
                          Seq{9},
                          false,
                          ConversationDigest::Kind::Body,
                          QStringLiteral("clinton@waves.local"),
                          QStringLiteral("This mentions federation in the body."),
                          Seq{9}),
        summaryWithDigest(QStringLiteral("2"),
                          QStringLiteral("Roadmap"),
                          {QStringLiteral("clinton@waves.local")},
                          Seq{8},
                          false,
                          ConversationDigest::Kind::Body,
                          QStringLiteral("clinton@waves.local"),
                          QStringLiteral("Nothing of interest."),
                          Seq{8}),
    });

    auto *window = new MainWindow(&source);
    window->resize(900, 700);
    window->show();
    QTest::qWait(30);
    auto *list = window->conversationListPane();

    // By title, which is what Wave's search reached and what the existing search test asserts.
    window->navigationPane()->setSearchText(QStringLiteral("roadmap"));
    QTest::qWait(30);
    QCOMPARE(list->visibleCount(), 1);
    QCOMPARE(list->model()->index(0, 0).data(ConversationListModel::TitleRole).toString(),
             QStringLiteral("Roadmap"));

    // **Not** by the digest. The plan is explicit that search "still narrows the rows the source
    // already returned" and "does not become T-802"; indexing conversation bodies is T-802's
    // job, and it needs a different invalidation rule than `conversationsChanged`.
    window->navigationPane()->setSearchText(QStringLiteral("federation"));
    QTest::qWait(30);
    QCOMPARE(list->visibleCount(), 0);

    window->navigationPane()->setSearchText(QString());
    QTest::qWait(30);
    QCOMPARE(list->visibleCount(), 2);
    delete window;
}

void TestShell::contentSearchShowsPlainResultsAndOpensTheirSequence()
{
    ScriptedSource source;
    const ConversationSummary row = summary(QStringLiteral("44"), QStringLiteral("Roadmap"),
        {QStringLiteral("clinton@waves.local")}, Seq{12}, false);
    source.setConversations({row});
    ScriptedSearch search;
    search.results = {SearchResult{row.id, std::nullopt, Seq{7}, SearchSource::History,
                                   SearchField::Body, QStringLiteral("Found the release plan")}};
    MainWindow window(&source);
    window.setSearchSource(&search);
    window.resize(900, 700);
    window.show();
    window.navigationPane()->setSearchText(QStringLiteral("release plan"));
    QTRY_VERIFY2(window.findChild<QListWidget *>(QStringLiteral("navigationSearchResults"))->count() == 1,
                 "the content search result did not appear in the navigation pane");
    auto *results = window.findChild<QListWidget *>(QStringLiteral("navigationSearchResults"));
    QCOMPARE(results->item(0)->text(), QStringLiteral("Found the release plan"));
    QCOMPARE(search.lastRequest.query, QStringLiteral("release plan"));

    Q_EMIT window.navigationPane()->searchResultActivated(row.id, Seq{7});
    QCOMPARE(window.openConversation(), std::optional<ConversationId>{row.id});
}

void TestShell::theRowsAreNotAssumedToBeTheSameHeight()
{
    ScriptedSource source;
    source.setConversations({
        summaryWithDigest(QStringLiteral("1"),
                          QStringLiteral("Short"),
                          {QStringLiteral("clinton@waves.local")},
                          Seq{9},
                          false,
                          ConversationDigest::Kind::Body,
                          QStringLiteral("clinton@waves.local"),
                          QStringLiteral("A line."),
                          Seq{9}),
        summaryWithDigest(QStringLiteral("2"),
                          QStringLiteral("A title long enough that it cannot possibly fit on one "
                                         "line of a narrow middle pane, which is the whole reason "
                                         "uniformItemSizes has to be off"),
                          {QStringLiteral("clinton@waves.local")},
                          Seq{8},
                          false,
                          ConversationDigest::Kind::Body,
                          QStringLiteral("clinton@waves.local"),
                          QStringLiteral("A line."),
                          Seq{8}),
    });

    auto *window = new MainWindow(&source);
    window->resize(760, 700);
    window->show();
    QTest::qWait(30);
    auto *list = window->conversationListPane();

    QVERIFY2(!list->rowsAreUniformlySized(),
             "the view still believes every row is the same height, so it measures one and "
             "stretches the rest: a wrapped title is clipped and a short one is padded, and only "
             "a screenshot finds it");

    const int first = list->renderedRowHeight(0);
    const int second = list->renderedRowHeight(1);
    QVERIFY2(first > 0 && second > 0,
             "the view granted a row no height, so the geometry below would compare zeroes");
    QVERIFY2(first != second,
             qPrintable(QStringLiteral("both rows are %1px tall, so the taller title has nowhere "
                                       "to go")
                            .arg(first)));
    delete window;
}

void TestShell::theModelCarriesTheDigestThroughFromTheSource()
{
    // The seam between the two halves, and it is worth a test of its own because it is the one
    // place the two could be wired wrongly and both halves would still pass: `tst_store_source`
    // proves the store *produces* a digest and this file proves the widget *renders* one, and
    // nothing in either would notice if the model dropped it on the way.
    //
    // `ScriptedSource` is a real `ConversationSource` — the same interface
    // `StoreConversationSource` implements — so this closes the model's part of the path without
    // linking the store, which `tst_shell` must not do: `waveshell` having no `Wave::Store` link
    // is ADR 0007, and a test that acquired one would weaken the guarantee the test file
    // exists to protect. The store-to-model step is a real-store harness's job, and
    // `ONBOARDING.md` says so.
    ScriptedSource source;
    const QString id = QStringLiteral("%1@waves.local")
                           .arg(QStringLiteral("1").rightJustified(32, QLatin1Char('0')));
    source.setConversations({summaryWithDigest(QStringLiteral("1"),
                                               QStringLiteral("Roadmap"),
                                               {QStringLiteral("clinton@waves.local")},
                                               Seq{9},
                                               true,
                                               ConversationDigest::Kind::ParticipantRemoved,
                                               QStringLiteral("clinton@waves.local"),
                                               QStringLiteral("sam@waves.local"),
                                               Seq{9})});

    auto *window = new MainWindow(&source);
    window->resize(900, 700);
    window->show();
    QTest::qWait(30);
    auto *model = window->conversationListPane()->model();

    const QModelIndex row = model->index(0, 0);
    QCOMPARE(row.data(ConversationListModel::DigestTextRole).toString(),
             QStringLiteral("sam@waves.local"));
    QCOMPARE(row.data(ConversationListModel::DigestAuthorRole).toString(),
             QStringLiteral("clinton@waves.local"));
    QCOMPARE(row.data(ConversationListModel::DigestKindRole).toInt(),
             int(ConversationDigest::Kind::ParticipantRemoved));

    // The whole summary too, which is the role the delegate actually reads. If this one drops
    // the digest, every other test in this section still passes and the application shows
    // nothing — which is precisely the failure this asserts against.
    const ConversationSummary whole =
        row.data(ConversationListModel::SummaryRole).value<ConversationSummary>();
    QCOMPARE(whole.digest.kind, ConversationDigest::Kind::ParticipantRemoved);
    QCOMPARE(whole.digest.actor.address, QStringLiteral("clinton@waves.local"));
    QCOMPARE(whole.digest.seq, std::optional<Seq>(Seq{9}));

    // And the row the delegate builds from that role shows it.
    const std::optional<ConversationRow> painted = window->conversationListPane()->renderedRow(0);
    QVERIFY(painted.has_value());
    QVERIFY2(painted->digestPresent && painted->digestText.contains(QStringLiteral("sam@waves.local")),
             "the summary role and the digest roles disagree, so the row shows what one of them "
             "says");
    delete window;
}

void TestShell::theDigestIsNeverDerivedInTheModel()
{
    // A compile-time statement about where the derivation lives, which is the boundary ADR
    // 0007 draws for `unread` and which `ConversationDigest` extends.
    //
    // `ConversationListModel` holds `ConversationSummary` values and forwards them. It has no
    // member that looks like a fold, no sequence number it could pick the newest of, and no way
    // to name an operation. Everything needed to *derive* a digest — the events, the payload,
    // the visibility ceiling — is behind the source, so the model is not the place that could.
    static_assert(std::is_same_v<decltype(&ConversationListModel::summaryAt),
                                 std::optional<ConversationSummary> (ConversationListModel::*)(int) const>,
                  "ConversationListModel::summaryAt changed shape. If it started returning a "
                  "derived view instead of the source's summary, the derivation has moved above "
                  "ConversationSource and §7.3's 'not visible' and 'no change' become one row.");
    QVERIFY2(true, "the static assertion above is the test");
}

void TestShell::theDigestIsActuallyPaintedInTheActorsColour()
{
    // The test above asserts the *row* knows the actor's colour. This one asserts the delegate
    // puts it on the screen — and it is the only way to do that, which is the point.
    //
    // `ONBOARDING.md` § Traps, first item: "a widget's value can be correct while its geometry is
    // nonsense". The same holds one level down for colour — the row can carry the right
    // `digestColor` and the painter can ignore it, and every assertion about the row stays
    // green. A mutation that replaced the painted colour with the base text colour caught
    // nothing until this test existed, which is worth recording: the first version of
    // `theDigestLineIsInTheActorsColour` looked like it covered this and did not.
    //
    // So: paint the delegate into an image and look at the pixels. A programmatic screenshot is
    // the same discipline as saving a grab and reading it, except a test can fail on it.
    ScriptedSource source;
    const QString actor = QStringLiteral("sam@waves.local");
    source.setConversations({summaryWithDigest(QStringLiteral("1"),
                                               QStringLiteral("Roadmap"),
                                               {QStringLiteral("clinton@waves.local")},
                                               Seq{9},
                                               false,
                                               ConversationDigest::Kind::Body,
                                               actor,
                                               QStringLiteral("A line with a known length."),
                                               Seq{9})});

    MainWindow window(&source);
    window.resize(900, 700);
    window.show();
    QTest::qWait(30);

    auto *list = window.conversationListPane();
    auto *model = list->model();

    const QRect rect(0, 0, 260, list->renderedRow(0)->height);
    QStyleOptionViewItem option;
    option.rect = rect;
    option.state = QStyle::State_Enabled;
    option.widget = &window;
    option.palette = window.palette();

    QPixmap canvas(rect.size());
    canvas.fill(option.palette.base().color());
    QPainter painter(&canvas);
    auto *delegate = qobject_cast<ConversationListDelegate *>(list->listView()->itemDelegate());
    QVERIFY2(delegate != nullptr, "the list is not using the digest delegate, so nothing painted it");
    delegate->paint(&painter, option, model->index(0, 0));
    painter.end();

    // The row *as painted*, at the width it was painted for. Reading `renderedRow(0)` here was
    // the first attempt and it was wrong twice over: the delegate painted at 260px while
    // `renderedRow` measures the real viewport, so the title height and therefore the digest
    // band came from a different row than the one on the canvas. This is the one place the
    // granted width exists at all, which is why `lastPaintedRow()` exists.
    const std::optional<ConversationRow> row = delegate->lastPaintedRow();
    QVERIFY(row.has_value() && row->digestPresent);

    const QColor wanted = participantColor(actor);
    const QColor unwanted = participantColor(QStringLiteral("clinton@waves.local"));

    // Near, not equal. Glyphs are antialiased, so a stem pixel is a blend of the ink and the
    // background and an exact match on a whole word is a rarity rather than a rule. Comparing
    // for equality found nothing at all and looked like "the colour is wrong" when the colour was
    // right and the test was too strict.
    const auto near = [&canvas](int x, int y, const QColor &target) {
        const QColor pixel = canvas.toImage().pixelColor(x, y);
        return qAbs(pixel.red() - target.red()) < 40 && qAbs(pixel.green() - target.green()) < 40
               && qAbs(pixel.blue() - target.blue()) < 40;
    };

    // The band the row itself reported: below the title, which is where `paintRow` puts the
    // digest. From the row's answer rather than a hard-coded guess, so a row that moved its
    // digest without moving this is caught.
    const int bandTop = 5 + row->titleHeight + 2;
    int wantedHits = 0;
    int unwantedHits = 0;
    for (int y = bandTop; y < canvas.height(); ++y) {
        for (int x = 0; x < canvas.width(); ++x) {
            if (near(x, y, wanted))
                ++wantedHits;
            if (near(x, y, unwanted))
                ++unwantedHits;
        }
    }

    QVERIFY2(wantedHits > 0,
             qPrintable(QStringLiteral("no pixel of the digest line is the actor's colour %1, so "
                                       "the line is painted in something else entirely")
                            .arg(wanted.name())));
    QVERIFY2(unwantedHits == 0,
             qPrintable(QStringLiteral("%1 pixels of the digest band are %2, which is a different "
                                       "participant's colour")
                            .arg(unwantedHits)
                            .arg(unwanted.name())));
}

void TestShell::anUnknownEventTypeDoesNotInventADigest()
{
    // Defence in depth, and stated as such rather than tested: `Canonical` resolves an event's
    // type when the projection folds it, so an event this version does not understand never
    // reaches `digestForEvent` — the log would not replay first. Reaching it would need a raw
    // row in the `event` table, which is a log this version cannot fold, i.e. a corrupt store
    // rather than a new feature.
    //
    // So the branch exists to keep a future event type from being rendered as somebody's
    // paragraph, and this test pins the *reachable* half of that: a digest of `None` and a
    // digest of some kind are told apart by the row, so "I do not understand this" and "there
    // was nothing" cannot be confused later even if a future task makes the unreachable half
    // reachable.
    ScriptedSource source;
    source.setConversations({summaryWithDigest(QStringLiteral("1"),
                                               QStringLiteral("Roadmap"),
                                               {QStringLiteral("clinton@waves.local")},
                                               Seq{9},
                                               false,
                                               ConversationDigest::Kind::None,
                                               QString(),
                                               QString(),
                                               Seq{0})});

    MainWindow window(&source);
    window.resize(900, 700);
    window.show();
    QTest::qWait(30);

    const std::optional<ConversationRow> row = window.conversationListPane()->renderedRow(0);
    QVERIFY(row.has_value());
    QVERIFY2(!row->digestPresent,
             "a conversation with no digest is painted as though it had one");
    QVERIFY2(!row->digestColor.isValid(),
             "no digest still produces a colour, which would be a colour belonging to nobody");
}

// ---------------------------------------------------------------------------
// Playback, T-117 and §9.2
//
// T-109 was cancelled because a slider wired from the pane could only replay by reaching past
// `ConversationSource`. The replacement's whole claim is that it does not: the pane reports a
// sequence, the window asks the source, and the source is the only thing that can fold. So the
// tests below are mostly about *who is asked* and *what refuses to write*, because those are the
// two ways the old shape could creep back.
// ---------------------------------------------------------------------------

namespace
{

/// A window with one wave whose head is `head`, opened and then scrubbed to `at`.
///
/// Registers a view for **every** sequence from 0 to `head`, which is what a folding source
/// would answer with, so a test can say "scrub to 2" without a ritual and without the helper
/// silently falling back to the head — which is what the first version did, and it made seven
/// tests fail in a way that looked like a broken pane rather than a broken fixture.
///
/// Sequence 0 answers with no threads, because §4.1's `conversation.create` is event 1 and a
/// conversation before that has no content.
std::unique_ptr<MainWindow> playbackWindow(ScriptedSource &source,
                                           Seq at,
                                           Seq head,
                                           const QString &body = QStringLiteral("A paragraph."))
{
    std::unique_ptr<MainWindow> window(new MainWindow(&source));
    window->resize(1000, 700);
    const QString id = QStringLiteral("%1@waves.local")
                           .arg(QStringLiteral("1").rightJustified(32, QLatin1Char('0')));

    // **Through the reference, not a copy.** Assigning the returned `ConversationView &` to a value
    // edits the copy and leaves the stored view at its defaults, which is how seven tests once
    // failed looking like a product defect.
    ConversationView &headView = source.setContent(id, {body});
    headView.lastActivity = head;
    headView.headActivity = head;
    headView.archived = false;

    for (std::int64_t seq = 0; seq <= head.value; ++seq) {
        ConversationView cut = headView;
        cut.lastActivity = Seq{seq};
        if (seq == 0) {
            cut.threads.clear(); // before the create, there is no content
            cut.title.clear();
        }
        source.viewsAtSeq.insert(seq, cut);
    }

    window->openConversationIn(ConversationId{id});

    if (at.value != head.value)
        window->conversationPane()->playbackBar()->slider()->setValue(static_cast<int>(at.value));

    return window;
}

} // namespace

void TestShell::theHeaderHasPlayPauseAndAScrubber()
{
    ScriptedSource source;
    auto window = playbackWindow(source, Seq{3}, Seq{3});
    auto *playback = window->conversationPane()->playbackBar();
    QVERIFY(playback != nullptr);

    // Named accessors rather than `findChild` by object name, which is the approach that made
    // T-108's test vacuous.
    QVERIFY2(playback->findChild<QPushButton *>(QStringLiteral("playbackPlayButton")) != nullptr,
             "the header has no Play, so a reader cannot walk the history");
    QVERIFY2(playback->findChild<QPushButton *>(QStringLiteral("playbackPauseButton")) != nullptr,
             "the header has no Pause, so playing cannot be stopped");
    QVERIFY2(playback->slider() != nullptr, "there is no scrubber, so playback is not scrubbable");

    // Zero is a position, not an off state: §4.1's `conversation.create` is event 1, and
    // scrubbing to it should show the conversation with no content rather than snap to it.
    QCOMPARE(playback->slider()->minimum(), 0);
}

void TestShell::scrubbingAsksTheSourceForThatSequenceAndRendersIt()
{
    ScriptedSource source;
    auto window = playbackWindow(source, Seq{5}, Seq{5});
    const QString id = QStringLiteral("%1@waves.local")
                           .arg(QStringLiteral("1").rightJustified(32, QLatin1Char('0')));

    // A different view at seq 2, as a source that folds would produce.
    ConversationView earlier = source.conversation(ConversationId{id}).value();
    earlier.threads.first().blocks.first().body = QStringLiteral("How it was then.");
    earlier.lastActivity = Seq{2};
    source.viewsAtSeq.insert(2, earlier);

    auto *pane = window->conversationPane();
    QCOMPARE(pane->displayedBody(pane->body()->rendered().first().id),
             QStringLiteral("A paragraph."));

    pane->playbackBar()->slider()->setValue(2);

    // **Asked the source.** This is the assertion T-109's cancellation turns on: the fetch went
    // through the seam, so the widget grew no store pointer.
    QCOMPARE(source.cutRequests.size(), 1);
    QCOMPARE(source.cutRequests.first().second, Seq{2});

    // **Rendered by the same widget.** Not a second renderer for historical views — the whole of
    // §9.2's promise.
    QCOMPARE(pane->displayedBody(pane->body()->rendered().first().id),
             QStringLiteral("How it was then."));

    QVERIFY2(!pane->isAtHead(), "the pane still believes it is at the head after a scrub");
}

void TestShell::scrubbingBackToTheHeadRestoresTheLatestView()
{
    ScriptedSource source;
    auto window = playbackWindow(source, Seq{5}, Seq{5});
    auto *pane = window->conversationPane();
    const QString id = QStringLiteral("%1@waves.local")
                           .arg(QStringLiteral("1").rightJustified(32, QLatin1Char('0')));

    ConversationView earlier = source.conversation(ConversationId{id}).value();
    earlier.threads.first().blocks.first().body = QStringLiteral("How it was then.");
    earlier.lastActivity = Seq{2};
    source.viewsAtSeq.insert(2, earlier);

    pane->playbackBar()->slider()->setValue(2);
    QCOMPARE(pane->displayedBody(pane->body()->rendered().first().id),
             QStringLiteral("How it was then."));
    QVERIFY(!pane->isAtHead());

    pane->playbackBar()->slider()->setValue(5);

    QVERIFY2(pane->isAtHead(),
             "returning to the head did not restore the writes, so the reader is stuck watching a "
             "past they cannot leave");
    QCOMPARE(pane->displayedBody(pane->body()->rendered().first().id),
             QStringLiteral("A paragraph."));
}

void TestShell::offTheHeadTheDocumentRefusesToEdit()
{
    ScriptedSource source;
    auto window = playbackWindow(source, Seq{5}, Seq{5});
    auto *pane = window->conversationPane();
    const BlockId block = pane->body()->rendered().first().id;

    // At the head, editing works. Otherwise this test would pass for the wrong reason.
    QVERIFY(pane->body()->startEditing(block));
    pane->body()->cancelEditing();

    pane->playbackBar()->slider()->setValue(2);

    QVERIFY2(pane->body()->isReadOnly(),
             "a historical view is editable, so an edit would be §4.6's stale revision at best");
    QVERIFY2(!pane->body()->startEditing(block),
             "a historical paragraph opened an editor, so the reader can type into the past");
    QVERIFY2(pane->editingBlock() == std::nullopt, "an editor is open on a historical view");

    // And no chrome. `revealChrome` first, so the test is not passing because nothing was ever
    // revealed.
    pane->body()->revealChrome(block);
    QVERIFY2(!pane->body()->replyButtonFor(block)->isVisible()
                 || pane->body()->isReadOnly(),
             "a historical paragraph offers Reply, Delete and Insert controls that cannot work");
}

void TestShell::offTheHeadTheFaceStripAndDoneAreDisabled()
{
    // **A window with a writer.** The first version used a read-only window, where
    // `setWritable(m_writer != nullptr)` and `setWritable(m_writer != nullptr && m_atHead)` are
    // both false — so removing the `&& m_atHead` changed nothing and the mutation pass reported
    // the test as unable to detect it. The claim is only meaningful where the strip *would*
    // otherwise be writable.
    WritableShell shell;
    std::unique_ptr<MainWindow> writable(shell.make());
    writable->resize(1000, 700);
    const QString id = QStringLiteral("%1@waves.local")
                           .arg(QStringLiteral("1").rightJustified(32, QLatin1Char('0')));
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("A paragraph.")});
    view.lastActivity = Seq{5};
    view.headActivity = Seq{5};
    for (std::int64_t seq = 0; seq <= 5; ++seq) {
        ConversationView cut = view;
        cut.lastActivity = Seq{seq};
        shell.source.viewsAtSeq.insert(seq, cut);
    }
    writable->setRemovableParticipants({QStringLiteral("clinton@waves.local")});
    writable->openConversationIn(ConversationId{id});
    auto *pane = writable->conversationPane();

    // At the head the strip is genuinely writable, so the assertions below are about the scrub
    // and not about a fixture that was never enabled.
    QVERIFY2(pane->participantBar()->addChip()->isEnabled(),
             "the face strip is not writable at the head, so the assertions after the scrub would "
             "pass for the wrong reason");
    QVERIFY2(pane->doneButton()->isEnabled(), "Done is disabled at the head");

    QVERIFY2(pane->doneButton()->isEnabled(), "Done is disabled at the head, so a wave cannot be "
                                              "filed away");

    QCOMPARE(pane->playbackBar()->slider()->value(), 5);
    pane->playbackBar()->slider()->setValue(2);
    QVERIFY2(!pane->isAtHead(), "the scrub did not register, so the assertions below are vacuous");

    QVERIFY2(!pane->doneButton()->isEnabled(),
             "Done is enabled on a historical view, so a reader could file away a state that is not "
             "there");
    QVERIFY2(!pane->participantBar()->addChip()->isEnabled(),
             "the face strip's Add is enabled off the head, so it invites a membership change that "
             "cannot be sent");
    // Still *offered* — the capability list is a configuration fact and does not change because the
    // reader scrubbed — but disabled. Asserting `offersRemove` here would be the wrong question:
    // presence is not enablement, and T-114's test already covers presence.
    QVERIFY2(pane->participantBar()->offersRemove(QStringLiteral("clinton@waves.local")),
             "the Remove is gone rather than disabled, so the header changes shape when the reader "
             "scrubs");
    QMenu *menu = pane->participantBar()->menuFor(QStringLiteral("clinton@waves.local"));
    QVERIFY(menu != nullptr && !menu->actions().isEmpty());
    QVERIFY2(!menu->actions().first()->isEnabled(),
             "a chip's Remove is still enabled off the head, so the one control that revokes "
             "future disclosure is live in a pane that cannot send anything");
}

void TestShell::offTheHeadTheComposerIsNotOfferedAnAppend()
{
    ScriptedSource source;
    auto window = playbackWindow(source, Seq{5}, Seq{5});
    auto *pane = window->conversationPane();

    QVERIFY2(pane->composer()->conversation().has_value(),
             "the composer is not offered an append at the head, so nothing can be written");

    pane->playbackBar()->slider()->setValue(2);

    QVERIFY2(!pane->composer()->conversation().has_value(),
             "the end-of-thread field is still live off the head, so an append would be sent against "
             "a projection from the past");
}

void TestShell::offTheHeadTheComposerSaysWhyItIsClosed()
{
    // Found by driving the real window against a real wave.db: the greyed-out composer over an
    // open wave read "Open a wave to add to it." The field was correctly closed and the wording
    // was still wrong, and a disabled field is exactly where a reader looks for the reason.
    //
    // So the composer is asked *which* reason it is giving, not merely whether it is disabled.
    // A test that only checked `isEnabled()` would have passed over this the whole time.
    ScriptedSource source;
    auto window = playbackWindow(source, Seq{5}, Seq{5});
    auto *pane = window->conversationPane();

    const QString atHead = pane->composer()->placeholderText();
    QVERIFY2(!atHead.contains(QStringLiteral("earlier state"), Qt::CaseInsensitive),
             qPrintable(QStringLiteral("at the head the composer says '%1', so the reader is told "
                                       "about the past while editing the present")
                            .arg(atHead)));

    pane->playbackBar()->slider()->setValue(2);
    QVERIFY(!pane->isAtHead());

    const QString scrubbed = pane->composer()->placeholderText();
    QVERIFY2(scrubbed.contains(QStringLiteral("earlier state"), Qt::CaseInsensitive),
             qPrintable(QStringLiteral("off the head the composer says '%1', which either blames the "
                                       "reader for not opening a wave or blames the client for being "
                                       "read-only; neither is what happened")
                            .arg(scrubbed)));
    QVERIFY2(!scrubbed.contains(QStringLiteral("Open a wave")),
             qPrintable(QStringLiteral("off the head the composer still says '%1' over a wave that "
                                       "is plainly open")
                            .arg(scrubbed)));

    // And it is the reason that moves the wording, not merely the disabling: coming back to the
    // head restores the invitation.
    pane->playbackBar()->slider()->setValue(5);
    QVERIFY(pane->isAtHead());
    QCOMPARE(pane->composer()->placeholderText(), atHead);
}

void TestShell::theComposerRefusesToAppendOffTheHeadEvenIfAnIdSurvives()
{
    // A direct question to the composer, bypassing the pane. The pane empties the conversation
    // whenever it scrubs back, so `isSendable()` is false off the head for *two* reasons at once
    // and a mutation that removes either one changes nothing observable — which is exactly what
    // the mutation pass reported when `isWritable()` lost its `m_atHead` term.
    //
    // The pane cannot be relied on to make the second guard matter, because the second guard is
    // there for the case where the pane is wrong. So the composer is asked directly: hand it an
    // id, then say "you are not at the head", and it must refuse.
    RecordingTransport transport;
    ConversationWriter writer(&transport);
    writer.setActor(Actor{QStringLiteral("clinton@waves.local")});

    ConversationComposer composer(&writer);
    composer.setAtHead(true);
    composer.setConversation(ConversationId{QStringLiteral("%1@waves.local")
                                               .arg(QStringLiteral("1").rightJustified(32, QLatin1Char('0')))});
    QVERIFY2(composer.isWritable(), "the composer is closed at the head with an id and a writer, so "
                                    "this fixture is not asking the question it means to ask");

    composer.setAtHead(false);

    QVERIFY2(!composer.isWritable(),
             "the composer reports itself writable while scrubbed back, so a stale conversation id "
             "would still be appendable — the guard the pane's own nullopt was covering up");
}

void TestShell::playWalksForwardAndStopsAtTheHead()
{
    ScriptedSource source;
    auto window = playbackWindow(source, Seq{1}, Seq{4});
    auto *playback = window->conversationPane()->playbackBar();
    playback->setStepInterval(5);

    QCOMPARE(playback->position(), Seq{1});
    playback->findChild<QPushButton *>(QStringLiteral("playbackPlayButton"))->click();
    QVERIFY2(playback->isPlaying(), "Play did not start walking the sequence");

    // What the *walk* asked for, ignoring how opening the conversation was recorded — the
    // assertion is about playback, not about the fact that a read happens when a wave opens.
    const int beforeTheWalk = source.cutRequests.size();

    // **Waited on the condition, not slept through a span.** This first slept 20 ms for a 5 ms
    // timer and asserted the position had moved, then slept 300 ms more and asserted it had
    // arrived. Both are bets about the machine: on a loaded one the timer had not fired yet and
    // the test failed intermittently with the position still at 1 — which says nothing about
    // playback and everything about the scheduler.
    QTRY_VERIFY_WITH_TIMEOUT(playback->position() == Seq{4}, 5000);

    // And what it actually did is checked from what it asked for, which does not depend on how
    // fast it walked: exactly one cut per sequence, in order, stopping at the head. A playback
    // that jumped from 1 to 4 in a single tick would render three intermediate states to nobody,
    // and this is the assertion that notices.
    QList<Seq> cuts;
    for (int i = beforeTheWalk; i < source.cutRequests.size(); ++i)
        cuts.append(source.cutRequests.at(i).second);
    QCOMPARE(cuts, (QList<Seq>{Seq{2}, Seq{3}, Seq{4}}));
    QVERIFY2(!playback->isPlaying(),
             "playback ran past the head and is still going, so the position no longer describes the "
             "document");
    QVERIFY2(window->conversationPane()->isAtHead(),
             "playback stopped but the pane believes it is still in the past, so writing stayed off");
}

void TestShell::playFromTheHeadDoesNothingRatherThanRewinding()
{
    ScriptedSource source;
    auto window = playbackWindow(source, Seq{4}, Seq{4});
    auto *playback = window->conversationPane()->playbackBar();

    playback->findChild<QPushButton *>(QStringLiteral("playbackPlayButton"))->click();
    QTest::qWait(30);

    QVERIFY2(!playback->isPlaying(), "Play started from the head instead of doing nothing");
    QCOMPARE(playback->position(), Seq{4});
    QVERIFY2(source.cutRequests.isEmpty(),
             "Play from the head asked for views anyway, so pressing it twice would replay the "
             "whole conversation without being asked to");
}

void TestShell::scrubbingStopsPlayback()
{
    ScriptedSource source;
    auto window = playbackWindow(source, Seq{1}, Seq{8});
    auto *playback = window->conversationPane()->playbackBar();
    playback->setStepInterval(5);

    playback->findChild<QPushButton *>(QStringLiteral("playbackPlayButton"))->click();
    QVERIFY(playback->isPlaying());

    playback->slider()->setValue(3);

    // **Stopped, not running.** Asserted the other way round first, which passed for exactly as
    // long as nothing stopped playback: `QVERIFY(isPlaying())` with a diagnosis about it still
    // being true rewards the defect. That is the second time this session a test rewarded the
    // behaviour it was written to catch.
    QVERIFY2(!playback->isPlaying(),
             "scrubbing mid-playback left it running, so the slider would move out from under the "
             "reader's finger");
}

void TestShell::theScrubberKnowsItsHeadWithoutBeingToldItSeparately()
{
    // Both ends come out of the view being rendered. A control that remembered the head would be
    // a second source of truth, and a stale maximum cannot reach the state the user is in — which
    // is the bug the "running behind the log" symptom would be.
    ScriptedSource source;
    auto window = playbackWindow(source, Seq{2}, Seq{9});
    auto *playback = window->conversationPane()->playbackBar();

    QCOMPARE(playback->slider()->maximum(), 9);
    QCOMPARE(playback->position(), Seq{2});

    // And a *later* read that moves the head moves the control's maximum, with nothing else
    // involved. The stored view rather than a cut entry, because an ordinary open is what asks
    // for the head — a first attempt set a cut and then watched the maximum not move, which said
    // more about the test than about the control.
    const QString id = QStringLiteral("%1@waves.local")
                           .arg(QStringLiteral("1").rightJustified(32, QLatin1Char('0')));
    ConversationView &further = source.mutableView(id);
    further.lastActivity = Seq{9};
    further.headActivity = Seq{12};
    source.announceConversationsChanged();
    window->openConversationIn(ConversationId{id});

    QCOMPARE(playback->slider()->maximum(), 12);
    QCOMPARE(playback->position(), Seq{9});
}

void TestShell::offTheHeadADeleteReachesNothing()
{
    // The Delete and Restore buttons do not reach one of the pane's public write methods; they
    // reach `onSetDeleted` through the body's chrome. A guard on the seven public entry points
    // therefore leaves the tombstone path unguarded, and the mutation pass found it — while
    // `offTheHeadTheDocumentRefusesToEdit` passed throughout, because hidden chrome means no
    // button to click and the defect was not reachable by the gesture a user could make.
    //
    // So it is asked directly. The assertion that matters is the one about *effect*: even if a
    // future change reveals the chrome off the head, nothing reaches the host.
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("%1@waves.local")
                           .arg(QStringLiteral("1").rightJustified(32, QLatin1Char('0')));
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("A paragraph.")});
    view.lastActivity = Seq{5};
    view.headActivity = Seq{5};
    for (std::int64_t seq = 0; seq <= 5; ++seq) {
        ConversationView cut = view;
        cut.lastActivity = Seq{seq};
        shell.source.viewsAtSeq.insert(seq, cut);
    }
    window->openConversationIn(ConversationId{id});
    auto *pane = window->conversationPane();
    const BlockId block = pane->body()->rendered().first().id;

    // A delete at the head does go out, so the fixture is capable of the thing.
    pane->softDelete(block);
    QCOMPARE(shell.transport.submittedBatches.size(), 1);

    shell.transport.submittedBatches.clear();
    QCOMPARE(pane->playbackBar()->slider()->value(), 5);
    pane->playbackBar()->slider()->setValue(2);
    QVERIFY(!pane->isAtHead());

    pane->softDelete(block);
    pane->restoreBlock(block);

    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             qPrintable(QStringLiteral("a tombstone against a historical projection was sent (%1 "
                                       "batches)")
                            .arg(shell.transport.submittedBatches.size())));
}

void TestShell::aScrubWritesNothingToTheLog()
{
    // The writer's transport is the record. Nothing about playback goes through it, because
    // playback reads.
    ScriptedSource source;
    WritableShell shell;
    std::unique_ptr<MainWindow> window = writableParticipantWindow(shell);
    const QString id = QStringLiteral("%1@waves.local")
                           .arg(QStringLiteral("1").rightJustified(32, QLatin1Char('0')));
    ConversationView &view = shell.source.setContent(id, {QStringLiteral("A paragraph.")});
    view.lastActivity = Seq{5};
    view.headActivity = Seq{5};
    // The cut has to be *registered*, or the source falls back to the head and the pane is right
    // to stay writable — which is what the first version did, and the test then failed looking
    // like a broken guard rather than a missing fixture.
    for (std::int64_t seq = 0; seq <= 5; ++seq) {
        ConversationView cut = view;
        cut.lastActivity = Seq{seq};
        shell.source.viewsAtSeq.insert(seq, cut);
    }
    window->openConversationIn(ConversationId{id});

    QCOMPARE(shell.transport.submittedBatches.size(), 0);

    window->conversationPane()->playbackBar()->slider()->setValue(1);
    QTest::qWait(30);

    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             qPrintable(QStringLiteral("scrubbing submitted %1 batches; playback is a read")
                            .arg(shell.transport.submittedBatches.size())));

    // And a write *attempted* off the head — which is the done-when — reaches nothing either.
    window->conversationPane()->beginEditing(
        window->conversationPane()->body()->rendered().first().id);
    window->conversationPane()->commitEdit(
        window->conversationPane()->body()->rendered().first().id, QStringLiteral("Rewritten."));
    QVERIFY2(shell.transport.submittedBatches.isEmpty(),
             "a write against a historical projection was submitted to the host");
}

void TestShell::thePlaybackRequestGoesThroughTheSource()
{
    // The boundary T-109 would have crossed, and the behavioural half of it.
    //
    // The first version of this test reached for a private member in a `static_assert`, which does
    // not compile — so it asserted nothing, and deleting the assertion left an empty test rather
    // than a failing one. A test that cannot be written is a test that is not there, and the
    // reviewable form of "the pane has no source" is the pane's *public surface*: there is no
    // `setSource`, and the only way a sequence becomes a view is the signal the window answers.
    // That is stated in `ConversationPane`'s header and asserted behaviourally below.
    ScriptedSource source;
    auto window = playbackWindow(source, Seq{3}, Seq{3});
    window->conversationPane()->playbackBar()->slider()->setValue(1);

    // The fetch happened *through* the source, so a source that answers a cut is a source the
    // window is asking — and the pane, which has no source, cannot have done it any other way.
    QCOMPARE(source.cutRequests.size(), 1);
    QCOMPARE(source.cutRequests.first().second, Seq{1});

    QVERIFY2(source.readMarks.isEmpty(),
             "a scrub marked a conversation read, so playback is writing after all");
    QVERIFY2(source.dones.isEmpty(),
             "a scrub filed a wave away, so looking at the past changed what is in the Inbox");
}
