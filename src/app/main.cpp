// SPDX-License-Identifier: GPL-3.0-or-later
#include <KAboutData>
#include <KLocalizedString>

#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>

#include "wave/ConversationSource.h"
#include "wave/EmptyConversationSource.h"
#include "wave/shell/ShellWindow.h"

namespace
{

/// The two identities a build can have.
///
/// This is the whole of the dev-build isolation, and it is the Corbomite
/// mechanism unchanged: a dev build gets a different application name, so
/// QStandardPaths hands it a different tree —
///
///     release   ~/.config/wave        ~/.local/share/wave
///     dev       ~/.config/wave-dev    ~/.local/share/wave-dev
///
/// so a debug build cannot read, migrate or corrupt a released build's
/// conversations. `ShellWindow` appends the matching "[Dev]" title.
QString componentName()
{
#ifdef WAVE_DEV_BUILD
    return QStringLiteral("wave-dev");
#else
    return QStringLiteral("wave");
#endif
}

QString displayName()
{
#ifdef WAVE_DEV_BUILD
    return i18n("Wave [Dev]");
#else
    return i18n("Wave");
#endif
}

} // namespace

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

    // Set before KAboutData so the isolation above does not depend on when
    // KAboutData::setApplicationData() gets around to it.
    QCoreApplication::setApplicationName(componentName());
    QCoreApplication::setOrganizationDomain(QByteArrayLiteral("wave.local"));

    KLocalizedString::setApplicationDomain("wave");

    KAboutData aboutData(componentName(),
                         displayName(),
                         QStringLiteral(WAVE_VERSION_STRING),
                         i18n("Conversation and document as one shared object"),
                         KAboutLicense::GPL_V3,
                         i18n("(c) 2026 Wave Contributors"));
    aboutData.setDesktopFileName(componentName());
    KAboutData::setApplicationData(aboutData);

    // No bundled icon yet: QIcon::fromTheme with a themed fallback, so a release
    // package picks up whatever the icon theme has rather than shipping one.
    app.setWindowIcon(QIcon::fromTheme(componentName(), QIcon::fromTheme(QStringLiteral("x-office-document"))));

    QCommandLineParser parser;
    parser.setApplicationDescription(aboutData.shortDescription());
    parser.addHelpOption();
    parser.addVersionOption();
    // Lets a smoke test prove the binary starts, lays out and paints with no
    // display and no timeout. Not a UI mode; it shows the real window and quits.
    const QCommandLineOption selfTestOption(QStringLiteral("self-test"),
                                            i18n("Show the window, then exit."));
    parser.addOption(selfTestOption);
    parser.process(app);

    // The source is constructed here and outlives the window, which is the whole
    // point of injecting it (ADR 0007): construction policy stays out of the widget
    // layer, and T-102 replaces this one line with a store-backed source without
    // touching the shell.
    //
    // `EmptyConversationSource` rather than a placeholder list of fake waves. There
    // is no conversation model until T-102 and no block rendering until T-103, and
    // an invented conversation is indistinguishable from a real one on screen.
    Wave::EmptyConversationSource source;

    Wave::MainWindow window(&source);
    window.show();

    if (parser.isSet(selfTestOption)) {
        return 0;
    }

    return app.exec();
}
