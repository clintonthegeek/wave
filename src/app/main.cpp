// SPDX-License-Identifier: GPL-3.0-or-later
#include "MainWindow.h"

#include <KAboutData>
#include <KLocalizedString>

#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>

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
/// conversations. `MainWindow` appends the matching "[Dev]" title. Nothing here
/// creates those directories; the store (T-002) will, and until then a dev build
/// leaves nothing behind.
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

    MainWindow window;
    window.show();

    if (parser.isSet(selfTestOption)) {
        return 0;
    }

    return app.exec();
}
