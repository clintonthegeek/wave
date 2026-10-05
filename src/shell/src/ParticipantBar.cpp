// SPDX-License-Identifier: GPL-3.0-or-later
#include "ParticipantBar.h"

#include <KLocalizedString>

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace Wave
{

ParticipantBar::ParticipantBar(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("participantBar"));

    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    // One gap between rows, none inside them. A block row measured at a two-pixel gap and a
    // two-pixel gap is a block row measured at the wrong height, so this is one value read in
    // one place rather than per row.
    m_layout->setSpacing(2);
}

ParticipantBar::~ParticipantBar() = default;

void ParticipantBar::setParticipants(const QStringList &participants, const QStringList &removable)
{
    m_shown = participants;

    if (m_shown.isEmpty()) {
        // Hidden rather than emptied: an empty wave gets no participant furniture at all,
        // including no "add somebody" row. The affordance for a conversation with nobody in it
        // is a question nobody asked.
        hide();
        return;
    }

    rebuild(removable);
    show();
}

void ParticipantBar::rebuild(const QStringList &removable)
{
    // Taken out of the layout and deleted immediately rather than `deleteLater`.
    //
    // `deleteLater` was a visible bug in `ConversationBody`: the old rows stayed children and
    // kept painting until the event loop got to them, so the bar showed the previous members
    // *and* the new one. Deleting is correct here for the reason it was correct there —
    // nothing holds a pointer to a row, and a row's own button handler is not on the stack
    // while its siblings are being replaced.
    for (QWidget *row : std::as_const(m_rows)) {
        m_layout->removeWidget(row);
        delete row;
    }
    m_rows.clear();

    // The add row goes with them, and the field and button are nulled *first* so nothing can
    // reach a widget that is about to be deleted. Leaving a dangling `m_field` is how the
    // previous version ended up reading text off an orphan.
    QWidget *oldAddRow = m_addRow;
    m_addRow = nullptr;
    m_field = nullptr;
    m_add = nullptr;
    if (oldAddRow) {
        m_layout->removeWidget(oldAddRow);
        delete oldAddRow;
    }

    for (const QString &address : std::as_const(m_shown)) {
        auto *row = new QWidget(this);
        row->setObjectName(QStringLiteral("participantRow"));

        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(8);

        auto *name = new QLabel(address, row);
        name->setObjectName(QStringLiteral("participantName"));
        QFont nameFont = name->font();
        nameFont.setItalic(true);
        name->setFont(nameFont);
        name->setToolTip(i18n("%1 is in this conversation.", address));
        rowLayout->addWidget(name);
        rowLayout->addStretch(1);

        // No button for an address the local user was not offered removal for. The capability
        // is a configuration fact, not an authorisation judgement — see the header.
        if (removable.contains(address)) {
            auto *remove = new QPushButton(row);
            remove->setObjectName(QStringLiteral("participantRemoveButton"));
            remove->setText(i18n("Remove"));
            remove->setToolTip(
                i18n("Remove %1 from this conversation. This ends future disclosure; it cannot "
                     "recall what they have already been sent (§4.4).",
                     address));
            remove->setFocusPolicy(Qt::NoFocus);
            remove->setCursor(Qt::PointingHandCursor);
            connect(remove, &QPushButton::clicked, this, [this, address] {
                Q_EMIT removeRequested(Actor{address});
            });
            rowLayout->addWidget(remove, 0, Qt::AlignTop);
            // Shown explicitly. A widget constructed with a visible parent starts hidden and
            // `addWidget` does not show it — the Reply button of T-106 was laid out, measured,
            // given a tooltip, answered to by name in tests, and invisible on screen.
            remove->show();
        }

        m_layout->addWidget(row);
        row->show();
        m_rows.insert(address, row);
    }

    // The add row, last: it acts on the conversation rather than describing it.
    m_addRow = new QWidget(this);
    m_addRow->setObjectName(QStringLiteral("participantAddRow"));
    QWidget *addRow = m_addRow;
    auto *addLayout = new QHBoxLayout(addRow);
    addLayout->setContentsMargins(0, 0, 0, 0);
    addLayout->setSpacing(8);

    m_field = new QLineEdit(addRow);
    m_field->setObjectName(QStringLiteral("participantField"));
    m_field->setPlaceholderText(i18n("someone@example.org"));
    m_field->setToolTip(i18n("Add somebody to this conversation, as <username>@<host> (§1.1). "
                             "They are added as a participant."));
    addLayout->addWidget(m_field, 1);

    m_add = new QPushButton(addRow);
    m_add->setObjectName(QStringLiteral("participantAddButton"));
    m_add->setText(i18n("Add"));
    m_add->setToolTip(i18n("Add this person to the conversation. Only an owner may (§4.3)."));
    m_add->setFocusPolicy(Qt::NoFocus);
    m_add->setCursor(Qt::PointingHandCursor);
    // Disabled until there is something to add, and refreshed on every keystroke — a button
    // that is enabled with an empty field invites a submission that can only be refused.
    m_add->setEnabled(false);
    connect(m_field, &QLineEdit::textChanged, this, [this](const QString &) { refreshAddEnabled(); });
    connect(m_add, &QPushButton::clicked, this, [this] {
        if (!m_field)
            return;
        const QString address = m_field->text().trimmed();
        if (address.isEmpty())
            return;
        Q_EMIT addRequested(Actor{address});
    });
    connect(m_field, &QLineEdit::returnPressed, this, [this] {
        if (m_add && m_add->isEnabled())
            m_add->click();
    });
    addLayout->addWidget(m_add, 0, Qt::AlignTop);

    m_layout->addWidget(addRow);
    addRow->show();
    // The bar's writability outlives a rebuild, so the fresh button starts in the right state
    // rather than waiting for a keystroke to discover it. Without this, a re-read between
    // opening a wave and typing re-disabled Add and the field became a dead end.
    refreshAddEnabled();
    m_field->show();
    m_add->show();
}

std::optional<Actor> ParticipantBar::pendingAddress() const
{
    if (!m_field)
        return std::nullopt;
    const QString address = m_field->text().trimmed();
    if (address.isEmpty())
        return std::nullopt;
    return Actor{address};
}

void ParticipantBar::clearPending()
{
    if (m_field)
        m_field->clear();
}

void ParticipantBar::setWritable(bool writable)
{
    m_writable = writable;
    if (m_field)
        m_field->setEnabled(writable);
    refreshAddEnabled();
    for (QWidget *row : std::as_const(m_rows)) {
        if (auto *remove = row->findChild<QPushButton *>(QStringLiteral("participantRemoveButton")))
            remove->setEnabled(writable);
    }
}

void ParticipantBar::refreshAddEnabled()
{
    // Both conditions, in one place. Deriving this in the textChanged handler from the
    // button's current state instead — "keep whatever it was, if there is text" — is the
    // shape that loses the read-only case: the field is disabled, the button's state is never
    // consulted again, and a read-only pane ends up with an enabled Add.
    if (m_add)
        m_add->setEnabled(m_writable && m_field && !m_field->text().trimmed().isEmpty());
}

} // namespace Wave
