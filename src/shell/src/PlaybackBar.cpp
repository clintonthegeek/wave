// SPDX-License-Identifier: GPL-3.0-or-later
#include "PlaybackBar.h"

#include <KLocalizedString>

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QTimer>

namespace Wave
{

PlaybackBar::PlaybackBar(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("playbackBar"));

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    // Wave's green bar, minus the colour: a play control that announces itself as a 2009
    // artefact is a costume, and §4 of ADR 0008 rejected "pixel-cloning the 2009 client". What
    // survives from it is the *shape* — a transport for history beside the document — because
    // that is the feature rather than the paint.
    m_play = new QPushButton(this);
    m_play->setObjectName(QStringLiteral("playbackPlayButton"));
    m_play->setText(i18n("Play"));
    m_play->setToolTip(i18n("Walk through this conversation's history, one sequence at a time."));
    m_play->setFocusPolicy(Qt::NoFocus);
    m_play->setCursor(Qt::PointingHandCursor);
    m_play->setIcon(QIcon::fromTheme(QStringLiteral("media-playback-start")));
    connect(m_play, &QPushButton::clicked, this, [this] { setPlaying(true); });
    layout->addWidget(m_play, 0);

    m_pause = new QPushButton(this);
    m_pause->setObjectName(QStringLiteral("playbackPauseButton"));
    m_pause->setText(i18n("Pause"));
    m_pause->setToolTip(i18n("Stop walking through the history."));
    m_pause->setFocusPolicy(Qt::NoFocus);
    m_pause->setCursor(Qt::PointingHandCursor);
    m_pause->setIcon(QIcon::fromTheme(QStringLiteral("media-playback-pause")));
    connect(m_pause, &QPushButton::clicked, this, [this] { setPlaying(false); });
    layout->addWidget(m_pause, 0);
    m_pause->hide(); // Shown while playing; the other two are shown here on purpose.

    const auto addSemanticButton = [this, layout](const QString &name, const QString &accessibleName,
                                                   const QString &icon, const QString &tooltip,
                                                   SemanticEventKind kind) {
        auto *button = new QPushButton(this);
        button->setObjectName(name);
        button->setAccessibleName(accessibleName);
        button->setIcon(QIcon::fromTheme(icon));
        button->setToolTip(tooltip);
        button->setFixedWidth(30);
        connect(button, &QPushButton::clicked, this,
                [this, kind] { Q_EMIT semanticEventRequested(kind, position()); });
        layout->addWidget(button, 0);
        return button;
    };
    m_nextEdit = addSemanticButton(QStringLiteral("playbackNextEditButton"), i18n("Next edit"),
                                   QStringLiteral("edit-rename"), i18n("Go to the next edit."),
                                   SemanticEventKind::Edit);
    m_nextContribution = addSemanticButton(
        QStringLiteral("playbackNextContributionButton"), i18n("Next contribution"),
        QStringLiteral("list-add"), i18n("Go to the next contribution."), SemanticEventKind::Contribution);
    m_nextParticipantChange = addSemanticButton(
        QStringLiteral("playbackNextParticipantChangeButton"), i18n("Next participant change"),
        QStringLiteral("system-users"), i18n("Go to the next participant change."),
        SemanticEventKind::ParticipantChange);

    // Zero is "before anything happened" — a legitimate position, not an off state. The slider's
    // minimum is therefore 0 and not 1, because §4.1's `conversation.create` is event 1 and
    // scrubbing to it should show the conversation with no content rather than snap to it.
    m_slider = new QSlider(Qt::Horizontal, this);
    m_slider->setObjectName(QStringLiteral("playbackSlider"));
    m_slider->setMinimum(0);
    m_slider->setMaximum(0);
    m_slider->setToolTip(i18n("Drag to look at this conversation as it was."));
    connect(m_slider, &QSlider::valueChanged, this, [this](int value) {
        // A drag stops playback. Leaving it running would move the slider out from under the
        // reader's finger, which is the least predictable thing a play control can do.
        if (m_timer && m_timer->isActive())
            setPlaying(false);
        Q_EMIT positionRequested(Seq{static_cast<std::int64_t>(value)});
    });
    layout->addWidget(m_slider, 1);

    m_label = new QLabel(this);
    m_label->setObjectName(QStringLiteral("playbackLabel"));
    QFont labelFont = m_label->font();
    labelFont.setPointSizeF(labelFont.pointSizeF() * 0.85);
    m_label->setFont(labelFont);
    m_label->setMinimumWidth(90);
    m_label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    layout->addWidget(m_label, 0);

    m_timer = new QTimer(this);
    m_timer->setInterval(180);
    connect(m_timer, &QTimer::timeout, this, &PlaybackBar::onTick);

    setRange(Seq{0}, Seq{0});

    // Shown explicitly: a widget constructed with a visible parent starts hidden and
    // `addWidget` does not show it. The Reply button of T-106 was laid out, measured,
    // tooltipped, answered to by name in tests, and invisible on screen.
    m_play->show();
    m_label->show();
}

PlaybackBar::~PlaybackBar() = default;

void PlaybackBar::setRange(Seq head, Seq at)
{
    m_head = head;

    // Clamped rather than trusted. A slider whose maximum is below its value inverts, and an
    // inverted slider does the opposite of what the reader asked for without saying so.
    const std::int64_t maximum = std::max<std::int64_t>(head.value, 0);
    const std::int64_t value = std::clamp<std::int64_t>(
        at.value, m_slider->minimum(), maximum);

    // Blocked, because assigning the range moves the value and that is not a scrub the reader
    // asked for: it would emit `positionRequested` and send the pane round the fold twice per
    // render. The position is set by `setPosition`, which is the only thing that moves the value
    // on purpose.
    const QSignalBlocker block(m_slider);
    m_slider->setMaximum(static_cast<int>(maximum));
    m_slider->setValue(static_cast<int>(value));
}

void PlaybackBar::setPosition(Seq at)
{
    const std::int64_t maximum = std::max<std::int64_t>(m_head.value, 0);
    const std::int64_t value = std::clamp<std::int64_t>(at.value, m_slider->minimum(), maximum);

    // Same reason as `setRange`: a render must not look like a scrub.
    if (m_slider->value() == static_cast<int>(value))
        return;
    const QSignalBlocker block(m_slider);
    m_slider->setValue(static_cast<int>(value));

    setAtHead(value >= maximum);
    refreshLabel();
}

void PlaybackBar::setAtHead(bool atHead)
{
    m_atHead = atHead;
    refreshLabel();
}

void PlaybackBar::setStepInterval(int milliseconds)
{
    if (m_timer)
        m_timer->setInterval(std::max(1, milliseconds));
}

bool PlaybackBar::isPlaying() const
{
    return m_timer && m_timer->isActive();
}

Seq PlaybackBar::position() const
{
    return Seq{m_slider ? m_slider->value() : 0};
}

void PlaybackBar::setPlaying(bool playing)
{
    if (!m_timer)
        return;

    if (!playing) {
        m_timer->stop();
        // Expressed through the buttons rather than directly, so "Play is the only way to start
        // and Pause the only way to stop" is one place. A reader who scrubs while playing lands
        // on the same state as one who pressed Pause, and a control whose state depends on which
        // button was last clicked is a control with two truths.
        if (m_pause)
            m_pause->hide();
        if (m_play)
            m_play->show();
        return;
    }

    // Already at the head: there is nothing to walk. Starting from the beginning is a *decision*
    // — the reader asked to replay, not to rewind — so this asks rather than assumes.
    if (m_atHead && m_slider && m_slider->value() >= m_slider->maximum())
        return;

    m_timer->start();
    if (m_play)
        m_play->hide();
    if (m_pause)
        m_pause->show();
}

void PlaybackBar::onTick()
{
    if (!m_slider || !m_timer)
        return;

    // Stop **at** the head rather than past it: the head is a state a reader can be left in and
    // every write is enabled there, so a timer that overshot would land on the same sequence
    // twice and report the position one event ahead of the document.
    if (m_slider->value() >= m_slider->maximum()) {
        setPlaying(false);
        setAtHead(true);
        refreshLabel();
        return;
    }

    // **Blocked, and this is load-bearing.** `valueChanged`'s handler stops playback, because a
    // drag should — but Play's own step is not a drag. Unblocked, the first increment stopped the
    // timer that issued it, so playback advanced exactly one sequence and gave up; the first
    // version of this walked 1 → 2 and reported "playback stopped at 2 of 4".
    //
    // The value is moved here and the request emitted explicitly below, so a step and a drag
    // differ in who asks rather than in a flag somebody has to remember to set.
    {
        const QSignalBlocker block(m_slider);
        m_slider->setValue(m_slider->value() + 1);
    }
    if (m_slider->value() >= m_slider->maximum()) {
        // The last step reached the head: stop now rather than on the following tick, so `isPlaying`
        // is false at the moment the view is writable again.
        setPlaying(false);
        setAtHead(true);
    }
    Q_EMIT positionRequested(Seq{static_cast<std::int64_t>(m_slider->value())});
}

void PlaybackBar::refreshLabel()
{
    if (!m_label || !m_slider)
        return;

    // What a reader wants to know is which end they are at, not two numbers. "Latest" for the
    // head — because a sequence number means nothing to anybody reading a conversation — and the
    // sequence they are standing on otherwise.
    if (m_atHead || m_slider->value() >= m_slider->maximum())
        m_label->setText(i18n("Latest"));
    else
        m_label->setText(i18n("at %1", m_slider->value()));
    m_label->setToolTip(m_atHead ? i18n("This is the most recent state of the conversation.")
                                 : i18n("You are looking at an earlier state. Writing is disabled "
                                        "until you return to the latest."));
}

} // namespace Wave
