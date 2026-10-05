// SPDX-License-Identifier: GPL-3.0-or-later
#include "ParticipantBar.h"

#include "ParticipantIdentity.h"

#include <KLocalizedString>

#include <QAction>
#include <QHBoxLayout>
#include <QIcon>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRectF>
#include <QToolButton>

namespace Wave
{

namespace
{

/// A filled dot in `color`, for a chip's icon.
///
/// Painted rather than `QIcon::fromTheme()`, and that is the one exception this file makes
/// to the icon convention. A themed icon answers "what kind of thing is this"; this answers
/// "which person is this", and there is no theme that knows the answer for an arbitrary
/// address. Deriving the pixmap is the whole of it.
///
/// A darker ring rather than no ring, so a chip on a dark background still has an edge.
QIcon colorSwatch(const QColor &color)
{
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(color.darker(150), 1));
    painter.setBrush(color);
    painter.drawEllipse(QRectF(1.5, 1.5, 13.0, 13.0));
    painter.end();
    return QIcon(pixmap);
}

} // namespace

ParticipantBar::ParticipantBar(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("participantBar"));

    m_layout = new QHBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    // One gap between chips, read in one place. The strip is one row, so this is the only
    // spacing there is, and a per-chip value would be one more place for the chips to disagree.
    m_layout->setSpacing(4);

    buildAddAffordance();

    // The chips go *before* the add chip, and this is where the add chip ended up. Held so a
    // rebuild inserts in front of it rather than appending after it and putting "+ Add" in
    // the middle of the conversation.
    m_addIndex = m_layout->indexOf(m_addChip);
    m_layout->addStretch(1);
}

ParticipantBar::~ParticipantBar() = default;

void ParticipantBar::buildAddAffordance()
{
    m_addChip = new QToolButton(this);
    m_addChip->setObjectName(QStringLiteral("participantAddChip"));
    m_addChip->setText(i18n("Add"));
    // Themed, because this one *is* "what kind of thing is this", and the theme has an answer.
    // The text stays alongside it so the control is still legible with no icon theme
    // installed at all — a bare "+" that renders as nothing is an affordance nobody can find.
    m_addChip->setIcon(QIcon::fromTheme(QStringLiteral("list-add-symbolic")));
    m_addChip->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_addChip->setToolTip(i18n("Add somebody to this conversation."));
    m_addChip->setFocusPolicy(Qt::NoFocus);
    m_addChip->setCursor(Qt::PointingHandCursor);
    // `InstantPopup` so a press opens the editor rather than waiting for a hold. A chip is
    // something you click.
    m_addChip->setPopupMode(QToolButton::InstantPopup);
    connect(m_addChip, &QToolButton::clicked, this, [this] { openAddEditor(); });
    m_layout->addWidget(m_addChip);
    // Shown explicitly. A widget constructed with a visible parent starts hidden and
    // `addWidget` does not show it — the Reply button of T-106 was laid out, measured,
    // given a tooltip, answered to by name in tests, and invisible on screen.
    m_addChip->show();

    // The popover. A `Qt::Popup` so Qt closes it when the user clicks elsewhere; a child of
    // `this` so it dies with the bar and so `findChild` can reach it whether or not it has
    // ever been opened.
    m_addPanel = new QWidget(this);
    m_addPanel->setObjectName(QStringLiteral("participantAddPanel"));
    m_addPanel->setWindowFlags(Qt::Popup);
    // Hidden from the outset, and *not* `show()`n by a parent's `show()`: a widget hidden on
    // purpose is the only kind a parent `show()` does not reverse. The add chip is the one
    // thing on this bar that is deliberately hidden until asked for.
    m_addPanel->hide();

    auto *panelLayout = new QHBoxLayout(m_addPanel);
    panelLayout->setContentsMargins(6, 4, 6, 4);
    panelLayout->setSpacing(6);

    m_addField = new QLineEdit(m_addPanel);
    m_addField->setObjectName(QStringLiteral("participantField"));
    m_addField->setPlaceholderText(i18n("someone@example.org"));
    m_addField->setToolTip(i18n("Add somebody to this conversation, as <username>@<host> (§1.1). "
                                 "They are added as a participant."));
    // Wide enough for a real address plus the host, because a popover that clips the address
    // it is asking you to type is a popover that gets the address wrong.
    m_addField->setMinimumWidth(240);
    panelLayout->addWidget(m_addField, 1);

    m_addSubmit = new QPushButton(m_addPanel);
    m_addSubmit->setObjectName(QStringLiteral("participantAddButton"));
    m_addSubmit->setText(i18n("Add"));
    m_addSubmit->setToolTip(i18n("Add this person to the conversation. Only an owner may (§4.3)."));
    m_addSubmit->setFocusPolicy(Qt::NoFocus);
    m_addSubmit->setCursor(Qt::PointingHandCursor);
    // Disabled until there is something to add, and refreshed on every keystroke — a button
    // that is enabled with an empty field invites a submission that can only be refused.
    m_addSubmit->setEnabled(false);
    connect(m_addSubmit, &QPushButton::clicked, this, [this] { submitPending(); });
    panelLayout->addWidget(m_addSubmit, 0, Qt::AlignTop);

    // Enter submits. Escape is not wired here, and that is a measured decision rather than an
    // omission: an event filter that caught `Qt::Key_Escape` and called `closeAddEditor` was
    // written, and deleting it outright left every test green — Qt closes a `Qt::Popup` on
    // Escape itself. So the handler was dead code carrying a comment that claimed it was
    // load-bearing, which is worse than having none. `escapeDismissesTheAddEditorWithoutSendingAnything`
    // still pins the behaviour, and pins it against the platform rather than against us: if Qt
    // ever stops dismissing its own popups on Escape, that test fails and this is where the
    // handler comes back.
    connect(m_addField, &QLineEdit::textChanged, this, [this](const QString &) { refreshSubmitEnabled(); });
    connect(m_addField, &QLineEdit::returnPressed, this, [this] { submitPending(); });

    m_addField->show();
    m_addSubmit->show();

    // The bar's writability outlives everything else here, so the fresh controls start in the
    // right state rather than waiting for a keystroke to discover it.
    refreshSubmitEnabled();
    m_addChip->setEnabled(m_writable);
}

void ParticipantBar::setParticipants(const QStringList &participants, const QStringList &removable)
{
    m_shown = participants;

    // Torn down either way, including for an empty list. Hiding the strip while leaving its
    // chips built is a bar that answers "three participants" to every question asked of it
    // while nothing at all is on screen — and the first thing anybody asks a hidden strip is
    // whether there is anything in it. `rebuild` deletes what is there before it adds
    // anything, so an empty list needs no special case.
    rebuild(removable);

    if (m_shown.isEmpty()) {
        // Hidden rather than emptied: an empty wave gets no participant furniture at all,
        // including no "add somebody" chip. The affordance for a conversation with nobody in
        // it is a question nobody asked.
        //
        // The editor closes with it. A popover left open above a strip that has just gone
        // hidden is a field floating over somebody else's wave, offering to add a
        // participant to it.
        closeAddEditor();
        hide();
        return;
    }

    show();
}

void ParticipantBar::rebuild(const QStringList &removable)
{
    // Taken out of the layout and deleted immediately rather than `deleteLater`.
    //
    // `deleteLater` was a visible bug in `ConversationBody`: the old rows stayed children and
    // kept painting until the event loop got to them, so the strip showed the previous
    // members *and* the new one. Deleting is correct here for the reason it was correct
    // there — nothing holds a pointer to a chip, and a chip's own menu handler is not on the
    // stack while its siblings are being replaced.
    //
    // Each chip's menu is parented to its chip, so it goes with it. That is why there is no
    // separate map of menus: `chip->menu()` is the only place one is ever found, which is
    // one fewer thing that can disagree about who a chip is for.
    for (QWidget *chip : std::as_const(m_chips)) {
        m_layout->removeWidget(chip);
        delete chip;
    }
    m_chips.clear();
    m_removeActions.clear();

    for (const QString &address : std::as_const(m_shown)) {
        auto *chip = new QToolButton(this);
        chip->setObjectName(QStringLiteral("participantChip"));
        // The address as a dynamic property, so a chip found in the widget tree can be asked
        // who it is for without a map. The map is still the lookup path — this is for tests
        // and for anyone walking the tree, which is how T-113's structural test finds rows.
        chip->setProperty("address", address);
        // §1.1's `<username>`: what a face strip has room for and what a reader recognises.
        // The full address is one hover away, which is the pair Wave used.
        chip->setText(participantLocalPart(address));
        chip->setIcon(colorSwatch(participantColor(address)));
        chip->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        chip->setIconSize(QSize(14, 14));
        chip->setToolTip(i18n("%1 is in this conversation.", address));
        chip->setFocusPolicy(Qt::NoFocus);
        chip->setCursor(Qt::PointingHandCursor);
        // Flat, and auto-raised, so a strip of chips reads as a strip and not as a toolbar.
        chip->setAutoRaise(true);

        // No menu for an address the local user was not offered removal for. The capability is
        // a configuration fact, not an authorisation judgement — see the header. A chip
        // without a menu is a label, and clicking it does nothing, which is correct: it is not
        // offering anything.
        if (removable.contains(address)) {
            auto *menu = new QMenu(chip);
            auto *remove = menu->addAction(i18n("Remove %1", address));
            remove->setObjectName(QStringLiteral("participantRemoveAction"));
            // §4.4 says removal revokes *future* disclosure and cannot recall what was
            // already sent. The address is in the action text because this is the one
            // irreversible-sounding thing in the strip, and the user should be sure which
            // person they are doing it to.
            connect(remove, &QAction::triggered, this, [this, address] {
                Q_EMIT removeRequested(Actor{address});
            });
            chip->setMenu(menu);
            chip->setPopupMode(QToolButton::InstantPopup);
            m_removeActions.insert(address, remove);
        }

        // Inserted before the add chip, each one after the last. A fixed insert index reverses
        // the strip: every chip lands in the same slot and pushes the previous one right, so a
        // three-member conversation drew as `zoe, ada, clinton`. `participants()` was right the
        // whole time — it reads `m_shown` — so nothing but the *geometry* disagreed with the
        // membership, which is the shape of defect this file's own history is full of.
        m_layout->insertWidget(m_addIndex + m_chips.size(), chip);
        chip->show();
        m_chips.insert(address, chip);
    }

    // Writability is reapplied to the fresh chips. Not inherited, because they are new
    // widgets and a `setWritable` that happened before this read said nothing to them.
    setWritable(m_writable);
}

QToolButton *ParticipantBar::chipFor(const QString &address) const
{
    return m_chips.value(address, nullptr);
}

bool ParticipantBar::offersRemove(const QString &address) const
{
    return m_removeActions.contains(address);
}

QMenu *ParticipantBar::menuFor(const QString &address) const
{
    QToolButton *chip = m_chips.value(address, nullptr);
    return chip ? chip->menu() : nullptr;
}

QStringList ParticipantBar::renderedLabels() const
{
    QStringList labels;
    labels.reserve(m_shown.size());
    for (const QString &address : std::as_const(m_shown))
        labels.append(participantLocalPart(address));
    return labels;
}

bool ParticipantBar::isAddEditorOpen() const
{
    return m_addPanel && !m_addPanel->isHidden();
}

void ParticipantBar::openAddEditor(const Actor &address)
{
    if (!m_addPanel || !m_addField)
        return;
    m_addField->setText(address.address);
    // Positioned under the add chip, left-aligned with it. A popover that appears in the
    // middle of the window is a popover nobody connects to the chip they clicked.
    m_addPanel->adjustSize();
    const QPoint below = m_addChip->mapToGlobal(QPoint(0, m_addChip->height()));
    m_addPanel->move(below);
    m_addPanel->show();
    m_addPanel->raise();
    // The field, not the panel: the panel is a `Qt::Popup` and takes focus, but saying which
    // widget should have it is the difference between the caret being there and not.
    m_addField->setFocus(Qt::PopupFocusReason);
    refreshSubmitEnabled();
}

void ParticipantBar::closeAddEditor()
{
    if (m_addPanel)
        m_addPanel->hide();
}

std::optional<Actor> ParticipantBar::pendingAddress() const
{
    if (!m_addField)
        return std::nullopt;
    const QString address = m_addField->text().trimmed();
    if (address.isEmpty())
        return std::nullopt;
    return Actor{address};
}

void ParticipantBar::clearPending()
{
    if (m_addField)
        m_addField->clear();
    closeAddEditor();
}

void ParticipantBar::submitPending()
{
    const std::optional<Actor> address = pendingAddress();
    if (!m_addField)
        return;
    // Emptied and closed whatever the answer turns out to be. Emptied on failure too: what
    // the field holds is this submission's address and nothing else, and the pane has the
    // address to put back if the host refuses. A leftover would make the next Enter send
    // something the user did not just type.
    m_addField->clear();
    closeAddEditor();
    if (!address.has_value())
        return;
    Q_EMIT addRequested(*address);
}

void ParticipantBar::setWritable(bool writable)
{
    m_writable = writable;
    if (m_addChip)
        m_addChip->setEnabled(writable);
    if (m_addField)
        m_addField->setEnabled(writable);
    if (m_addSubmit)
        m_addSubmit->setEnabled(writable && m_addField && !m_addField->text().trimmed().isEmpty());
    // The Remove action is disabled rather than removed. Removing it would make the chip's
    // menu empty, and an empty menu on a chip is a control that opens onto nothing — the
    // affordance would still be *offered*, just broken. Disabled says "not now", which is
    // the truth: this pane may not change membership.
    for (QAction *remove : std::as_const(m_removeActions)) {
        if (remove)
            remove->setEnabled(writable);
    }
    refreshSubmitEnabled();
}

void ParticipantBar::refreshSubmitEnabled()
{
    // Both conditions, in one place. Deriving this in the textChanged handler from the
    // button's current state instead — "keep whatever it was, if there is text" — is the
    // shape that loses the read-only case: the field is disabled, the button's state is never
    // consulted again, and a read-only pane ends up with an enabled Add.
    if (m_addSubmit)
        m_addSubmit->setEnabled(m_writable && m_addField && !m_addField->text().trimmed().isEmpty());
}

} // namespace Wave