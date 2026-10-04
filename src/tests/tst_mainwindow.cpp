// SPDX-License-Identifier: GPL-3.0-or-later
//
// The stage-0 deliverable is "an empty window that opens", so the harness proves
// the window opens and that the dev identity reaches the title. Nothing here
// tests a conversation, because there is no conversation yet.

#include "MainWindow.h"

#include <QTest>

class TestMainWindow : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void opensWithASensibleSize();
    void titleCarriesTheDevIdentity();
};

void TestMainWindow::opensWithASensibleSize()
{
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    // Wave is a wide, dense reading surface rather than a tall one: a
    // three-pane layout with a conversation open is roughly this shape.
    QVERIFY(window.width() >= 900);
    QVERIFY(window.height() >= 600);
    QVERIFY(window.centralWidget() != nullptr);
}

void TestMainWindow::titleCarriesTheDevIdentity()
{
    MainWindow window;
#ifdef WAVE_DEV_BUILD
    // The dev identity has to be visible, or two builds open side by side and
    // nobody can tell which is which.
    QVERIFY(window.windowTitle().endsWith(QStringLiteral("[Dev]")));
#else
    QVERIFY(!window.windowTitle().contains(QStringLiteral("[Dev]")));
#endif
    QVERIFY(!window.windowTitle().isEmpty());
}

QTEST_MAIN(TestMainWindow)
#include "tst_mainwindow.moc"
