// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QDialog>

class QLabel;
class QLineEdit;
class QListWidget;

namespace Wave
{

class PrivateReplyDialog final : public QDialog
{
    Q_OBJECT

public:
    PrivateReplyDialog(const Actor &creator, const QStringList &parentParticipants,
                       QWidget *parent = nullptr);

    QString title() const;
    QList<Actor> invitees() const;

private:
    void updateAudience();

    Actor m_creator;
    QLineEdit *m_title = nullptr;
    QLineEdit *m_additionalInvitees = nullptr;
    QListWidget *m_participants = nullptr;
    QLabel *m_audience = nullptr;
};

} // namespace Wave
