// SPDX-License-Identifier: GPL-3.0-or-later
#include "MainWindow.h"

#include <KLocalizedString>

#include <QLabel>
#include <QStatusBar>

namespace
{

QString applicationTitle()
{
    // The dev identity, exactly as Corbomite does it: same application name, a
    // different string, one #ifdef. No user-visible string in this file is a
    // bare literal.
#ifdef WAVE_DEV_BUILD
    return i18n("Wave [Dev]");
#else
    return i18n("Wave");
#endif
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(applicationTitle());
    resize(1100, 700);

    // Honest emptiness, not a mock-up. Everything below the seams does not exist
    // yet, and pretending otherwise would set an expectation this stage cannot
    // meet.
    auto *placeholder = new QLabel(i18n("Wave 0.1 — stage 0.\n"
                                       "There is no conversation model yet.\n"
                                       "What exists is the event-log protocol, the schema, and the three\n"
                                       "seams the rest of the project will be built against."),
                                  this);
    placeholder->setAlignment(Qt::AlignCenter);
    placeholder->setWordWrap(true);
    placeholder->setObjectName(QStringLiteral("stagePlaceholder"));
    setCentralWidget(placeholder);

    statusBar()->showMessage(i18n("Seams: WaveTransport (unimplemented), Document, FederationAdapter."));
}

MainWindow::~MainWindow() = default;
