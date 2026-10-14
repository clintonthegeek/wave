// SPDX-License-Identifier: GPL-3.0-or-later
#include "ChecklistEditorDialog.h"

#include <KLocalizedString>

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPushButton>
#include <QVBoxLayout>
#include <QUuid>

namespace Wave
{

ChecklistEditorDialog::ChecklistEditorDialog(const ChecklistData &initial, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(initial.label.isEmpty() ? i18n("Create checklist") : i18n("Edit checklist"));
    setObjectName(QStringLiteral("checklistEditorDialog"));
    auto *layout = new QVBoxLayout(this);
    auto *label = new QLabel(i18n("Checklist name"), this);
    m_label = new QLineEdit(initial.label, this);
    m_label->setObjectName(QStringLiteral("checklistLabelEditor"));
    layout->addWidget(label);
    layout->addWidget(m_label);

    auto *itemsLabel = new QLabel(i18n("Items"), this);
    m_items = new QListWidget(this);
    m_items->setObjectName(QStringLiteral("checklistItemsEditor"));
    for (const ChecklistItem &item : initial.items) {
        auto *row = new QListWidgetItem(item.text, m_items);
        row->setData(Qt::UserRole, item.id);
        row->setData(Qt::UserRole + 1, item.checked);
    }
    layout->addWidget(itemsLabel);
    layout->addWidget(m_items, 1);

    auto *itemActions = new QHBoxLayout;
    auto *add = new QPushButton(i18n("Add item…"), this);
    add->setObjectName(QStringLiteral("checklistAddItemButton"));
    auto *rename = new QPushButton(i18n("Rename…"), this);
    rename->setObjectName(QStringLiteral("checklistRenameItemButton"));
    auto *remove = new QPushButton(i18n("Remove"), this);
    remove->setObjectName(QStringLiteral("checklistRemoveItemButton"));
    itemActions->addWidget(add);
    itemActions->addWidget(rename);
    itemActions->addWidget(remove);
    layout->addLayout(itemActions);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    buttons->setObjectName(QStringLiteral("checklistEditorButtons"));
    buttons->button(QDialogButtonBox::Save)->setObjectName(QStringLiteral("checklistSaveButton"));
    layout->addWidget(buttons);

    connect(add, &QPushButton::clicked, this, &ChecklistEditorDialog::addItem);
    connect(rename, &QPushButton::clicked, this, &ChecklistEditorDialog::renameItem);
    connect(remove, &QPushButton::clicked, this, &ChecklistEditorDialog::removeItem);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

ChecklistData ChecklistEditorDialog::checklist() const
{
    ChecklistData result;
    result.label = m_label->text();
    for (int index = 0; index < m_items->count(); ++index) {
        const QListWidgetItem *row = m_items->item(index);
        result.items.append(ChecklistItem{row->data(Qt::UserRole).toString(), row->text(),
                                           row->data(Qt::UserRole + 1).toBool()});
    }
    return result;
}

void ChecklistEditorDialog::addItem()
{
    bool accepted = false;
    const QString text = QInputDialog::getText(this, i18n("Add checklist item"),
                                               i18n("Item text"), QLineEdit::Normal,
                                               QString(), &accepted);
    if (!accepted)
        return;
    auto *row = new QListWidgetItem(text, m_items);
    row->setData(Qt::UserRole, newItemId());
    row->setData(Qt::UserRole + 1, false);
    m_items->setCurrentItem(row);
}

void ChecklistEditorDialog::renameItem()
{
    QListWidgetItem *row = m_items->currentItem();
    if (!row)
        return;
    bool accepted = false;
    const QString text = QInputDialog::getText(this, i18n("Rename checklist item"),
                                               i18n("Item text"), QLineEdit::Normal,
                                               row->text(), &accepted);
    if (accepted)
        row->setText(text);
}

void ChecklistEditorDialog::removeItem()
{
    delete m_items->takeItem(m_items->currentRow());
}

QString ChecklistEditorDialog::newItemId() const
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-')).toLower();
}

} // namespace Wave
