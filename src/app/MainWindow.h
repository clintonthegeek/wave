// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QMainWindow>

/// The window that exists so the seams have somewhere to live.
///
/// It is a placeholder on purpose. T-101 builds the three-pane shell; putting
/// anything resembling a conversation list here now would be a fake UI, and a
/// fake UI is worse than an honest blank one because it looks like progress.
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;
};
