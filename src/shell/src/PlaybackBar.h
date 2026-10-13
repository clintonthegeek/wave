// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QWidget>

#include <optional>

class QLabel;
class QPushButton;
class QSlider;
class QTimer;

namespace Wave
{

/// Play, pause and a scrubber over the conversation's sequence — T-117, §9.2, and the
/// replacement for T-109's slider.
///
/// ## What it is and is not
///
/// It is a *control*: it holds the two ends of the scrubber and a timer, and it emits a
/// sequence. It does **not** hold a document, a projection, a store or a cursor. Every view it
/// shows is produced by `ConversationSource::conversation(id, upTo)` and comes back through the
/// pane, which is ADR 0007's whole argument: the thing that knows about sequences is behind a
/// seam, and the thing that draws is not.
///
/// The first version of playback here was a slider wired from the pane, and it was cancelled
/// (T-109) precisely because replaying from a widget means reaching past that seam. This is the
/// same feature with the cut moved to where the events are.
///
/// ## Why both ends come from the view
///
/// The maximum is the conversation's head and the value is where the current view is cut, and both
/// arrive in the `ConversationView` being rendered. The alternative — remembering the head here —
/// is a second source of truth that goes stale the moment somebody else writes, and a scrubber
/// whose maximum is stale cannot reach the state the user is in.
///
/// ## Off the head is read-only
///
/// The pane disables every write when the view is not at the head, and this control says so on
/// itself: scrubbing back puts the conversation into a state that cannot be written to, because
/// an edit against a historical projection would be §4.6's `StaleRevision` at best and a lost
/// paragraph at worst.
class PlaybackBar : public QWidget
{
    Q_OBJECT

public:
    explicit PlaybackBar(QWidget *parent = nullptr);
    ~PlaybackBar() override;

    /// Where the head is, and where the view currently is.
    ///
    /// `head` is the scrubber's maximum and `at` its value. A `head` below `at` — which a source
    /// should never report — clamps rather than inverts the slider, because an inverted slider
    /// makes dragging it do the opposite of what the user asked for, silently.
    void setRange(Seq head, Seq at);

    /// How many sequences `at` is from the head: 0 at the head, positive behind it.
    void setPosition(Seq at);

    /// Whether the view is at the head. Everything that writes is disabled when it is not.
    void setAtHead(bool atHead);

    /// Whether Play is running.
    bool isPlaying() const;

    /// Starts or stops walking the sequence forward, one step per tick, stopping at the head.
    ///
    /// A `QTimer` rather than a blocking loop, for the same reason everything else here is not a
    /// loop: the window has to stay responsive, and a reader watching playback must be able to
    /// scrub away from it — which stops it.
    void setPlaying(bool playing);

    /// The scrubber's value, as a sequence.
    Seq position() const;

    /// Milliseconds between steps while playing.
    void setStepInterval(int milliseconds);

    /// The scrubber, exposed so a test drives *it* rather than synthesising a drag. A scrub is a
    /// value, not a gesture, and testing the gesture would be testing Qt.
    QSlider *slider() const { return m_slider; }
    QPushButton *nextEditButton() const { return m_nextEdit; }
    QPushButton *nextContributionButton() const { return m_nextContribution; }
    QPushButton *nextParticipantChangeButton() const { return m_nextParticipantChange; }

Q_SIGNALS:
    /// The reader scrubbed to `seq`, or Play advanced to it. One signal for both: they are the
    /// same request, and the receiver has no reason to know which produced it.
    void positionRequested(const Wave::Seq &seq);
    void semanticEventRequested(Wave::SemanticEventKind kind, const Wave::Seq &after);

private:
    /// Advances one sequence and asks for the next view, or stops at the head.
    void onTick();

    /// Redraws the "Latest"/"at N" caption and its tooltip. Split out because three places
    /// change the state it describes and a caption that is refreshed from one of them is a caption
    /// that is wrong from the other two.
    void refreshLabel();

    QPushButton *m_play = nullptr;
    QPushButton *m_pause = nullptr;
    QPushButton *m_nextEdit = nullptr;
    QPushButton *m_nextContribution = nullptr;
    QPushButton *m_nextParticipantChange = nullptr;
    QSlider *m_slider = nullptr;
    QLabel *m_label = nullptr;
    QTimer *m_timer = nullptr;

    /// The conversation's head, and where the view is. Held so Play can tell "at the head" from
    /// "not yet", and so the slider's range can be restored — the *value* is the source of truth
    /// for the position, and these are only the bounds.
    Seq m_head;
    bool m_atHead = true;
};

} // namespace Wave
