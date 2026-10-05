// SPDX-License-Identifier: GPL-3.0-or-later
//
// The stage-0 deliverable was "an empty window that opens". T-101 changed that
// shape: there are three panes, they are wired to a ConversationSource, and the
// window has to still open and carry the dev identity.
//
// What this file deliberately does NOT test is the conversation model — there is
// none yet. `tst_shell` covers the shell. This file covers "the binary's window
// exists, is a sensible shape, and is identifiable", which is the part a user
// notices first and the part the source-list move could have broken.

#include "wave/shell/ShellWindow.h"

#include "wave/EmptyConversationSource.h"

#include <QStatusBar>
#include <QTest>

class TestMainWindow : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void opensWithASensibleSize();
    void titleCarriesTheDevIdentity();
    void describesItsSourceHonestly();
    void centralWidgetIsNotTheStageZeroPlaceholder();
};

void TestMainWindow::opensWithASensibleSize()
{
    Wave::EmptyConversationSource source;
    Wave::MainWindow window(&source);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    // Wave is a wide, dense reading surface rather than a tall one: a three-pane
    // layout with a conversation open is roughly this shape.
    QVERIFY2(window.width() >= 900,
             qPrintable(QStringLiteral("window is %1px wide; the three-pane shell needs at least 900")
                            .arg(window.width())));
    QVERIFY2(window.height() >= 600,
             qPrintable(QStringLiteral("window is %1px tall; a conversation plus a header needs at least 600")
                            .arg(window.height())));
    QVERIFY2(window.centralWidget() != nullptr,
             "the three-pane splitter replaces the stage-0 placeholder label");
}

void TestMainWindow::titleCarriesTheDevIdentity()
{
    Wave::EmptyConversationSource source;
    Wave::MainWindow window(&source);
#ifdef WAVE_DEV_BUILD
    // The dev identity has to be visible, or two builds open side by side and
    // nobody can tell which is which.
    QVERIFY(window.windowTitle().endsWith(QStringLiteral("[Dev]")));
#else
    QVERIFY(!window.windowTitle().contains(QStringLiteral("[Dev]")));
#endif
    QVERIFY(!window.windowTitle().isEmpty());
}

void TestMainWindow::describesItsSourceHonestly()
{
    Wave::EmptyConversationSource source;
    Wave::MainWindow window(&source);

    // The status bar must say what is behind the window. A build with no store
    // attached that claimed to have waves would be the dishonest shell this task
    // was written to avoid.
    const QString status = window.statusText();
    QVERIFY2(!status.isEmpty(),
             "the window says nothing about what it is showing, so an empty shell is indistinguishable from a broken one");
    QVERIFY2(status.contains(source.describe()),
             qPrintable(QStringLiteral("status bar text %1 does not name the source (%2)")
                            .arg(status, source.describe())));
}

void TestMainWindow::centralWidgetIsNotTheStageZeroPlaceholder()
{
    Wave::EmptyConversationSource source;
    Wave::MainWindow window(&source);

    // The stage-0 central widget was a QLabel named "stagePlaceholder". If that
    // name comes back, the shell did not replace it and this whole file is testing
    // the wrong binary.
    QVERIFY2(window.centralWidget()->objectName() != QStringLiteral("stagePlaceholder"),
             "the central widget is still the stage-0 placeholder, so the shell was not built into this target");
}

QTEST_MAIN(TestMainWindow)
#include "tst_mainwindow.moc"
