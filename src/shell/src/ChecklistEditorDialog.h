// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "wave/Types.h"

#include <QDialog>

class QLineEdit;
class QListWidget;

namespace Wave
{

class ChecklistEditorDialog final : public QDialog
{
    Q_OBJECT

public:
    explicit ChecklistEditorDialog(const ChecklistData &initial, QWidget *parent = nullptr);
    ChecklistData checklist() const;

private:
    void addItem();
    void renameItem();
    void removeItem();
    QString newItemId() const;

    QLineEdit *m_label = nullptr;
    QListWidget *m_items = nullptr;
};

} // namespace Wave
