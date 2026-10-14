// SPDX-License-Identifier: GPL-3.0-or-later
#include "PrivateReplyDialog.h"

#include <KLocalizedString>

#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QVBoxLayout>

namespace Wave
{

PrivateReplyDialog::PrivateReplyDialog(const Actor &creator,
                                       const QStringList &parentParticipants,
                                       QWidget *parent)
    : QDialog(parent)
    , m_creator(creator)
{
    setWindowTitle(i18n("Create private reply"));
    setObjectName(QStringLiteral("privateReplyDialog"));
    auto *layout = new QVBoxLayout(this);
    auto *anchorNotice = new QLabel(
        i18n("This private reply will be attached to the selected paragraph. Only you and the selected people will be included; other people in the parent will not be notified."),
        this);
    anchorNotice->setObjectName(QStringLiteral("privateReplyAnchorNotice"));
    anchorNotice->setWordWrap(true);
    layout->addWidget(anchorNotice);

    auto *titleLabel = new QLabel(i18n("Private reply title"), this);
    m_title = new QLineEdit(this);
    m_title->setObjectName(QStringLiteral("privateReplyTitle"));
    m_title->setPlaceholderText(i18n("Optional title"));
    layout->addWidget(titleLabel);
    layout->addWidget(m_title);

    auto *participantsLabel = new QLabel(i18n("Choose who joins"), this);
    m_participants = new QListWidget(this);
    m_participants->setObjectName(QStringLiteral("privateReplyParticipants"));
    for (const QString &address : parentParticipants) {
        if (address == creator.address)
            continue;
        auto *item = new QListWidgetItem(address, m_participants);
        item->setData(Qt::UserRole, address);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Unchecked);
    }
    layout->addWidget(participantsLabel);
    layout->addWidget(m_participants, 1);
    auto *additionalLabel = new QLabel(i18n("Invite people outside the parent by address"), this);
    m_additionalInvitees = new QLineEdit(this);
    m_additionalInvitees->setObjectName(QStringLiteral("privateReplyAdditionalInvitees"));
    m_additionalInvitees->setPlaceholderText(i18n("person@example.com, another@example.net"));
    layout->addWidget(additionalLabel);
    layout->addWidget(m_additionalInvitees);
    m_audience = new QLabel(this);
    m_audience->setObjectName(QStringLiteral("privateReplyAudience"));
    m_audience->setWordWrap(true);
    layout->addWidget(m_audience);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel,
                                         this);
    buttons->setObjectName(QStringLiteral("privateReplyButtons"));
    buttons->button(QDialogButtonBox::Save)->setText(i18n("Create private reply"));
    buttons->button(QDialogButtonBox::Save)->setObjectName(QStringLiteral("createPrivateReplyConfirm"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_participants, &QListWidget::itemChanged,
            this, &PrivateReplyDialog::updateAudience);
    connect(m_additionalInvitees, &QLineEdit::textChanged,
            this, &PrivateReplyDialog::updateAudience);
    updateAudience();
}

QString PrivateReplyDialog::title() const
{
    return m_title->text().trimmed();
}

QList<Actor> PrivateReplyDialog::invitees() const
{
    QList<Actor> result;
    QSet<QString> seen;
    for (int row = 0; row < m_participants->count(); ++row) {
        const QListWidgetItem *item = m_participants->item(row);
        if (item->checkState() == Qt::Checked) {
            const QString address = item->data(Qt::UserRole).toString();
            seen.insert(address);
            result.append(Actor{address});
        }
    }
    const QStringList extra = m_additionalInvitees->text().split(
        QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts);
    for (const QString &address : extra) {
        const QString trimmed = address.trimmed();
        if (trimmed.isEmpty() || trimmed == m_creator.address || seen.contains(trimmed))
            continue;
        seen.insert(trimmed);
        result.append(Actor{trimmed});
    }
    return result;
}

void PrivateReplyDialog::updateAudience()
{
    QStringList audience{m_creator.address};
    for (const Actor &invitee : invitees())
        audience.append(invitee.address);
    m_audience->setText(i18n("Included: %1", audience.join(QStringLiteral(", "))));
}

} // namespace Wave
