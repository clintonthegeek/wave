// SPDX-License-Identifier: GPL-3.0-or-later
#include <KAboutData>
#include <KLocalizedString>

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QIcon>
#include <QStandardPaths>

#include "wave/ConversationWriter.h"
#include "wave/EventStore.h"
#include "wave/LocalStore.h"
#include "wave/LocalTransport.h"
#include "wave/StoreConversationSource.h"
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

/// Where this installation keeps `wave.db` and `local.db`.
///
/// `QStandardPaths::AppDataLocation`, which resolves through the application name
/// set above and is therefore already dev-isolated. Created if absent: this is the
/// first version of the program to write anything, so somebody has to make the
/// directory. A later stage may move it; nothing above this function should care.
QString dataDirectory()
{
    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(path);
    return path;
}

/// Who this client is.
///
/// Stage 1 is a single local user with no accounts and no server, so there is
/// nothing to authenticate against — T-201 introduces users and sessions. What
/// exists here is an *address*, and it has to be explicit rather than defaulted:
///
///   * Read state is keyed by actor (protocol §6), so an invented address would
///     silently produce an empty inbox rather than an obvious failure.
///   * A conversation's `@host` names its authoritative provider (§1.1), and the
///     host is fixed at creation.
///
/// The value comes from `WAVE_ACTOR` so a developer can run two instances against
/// one store as two different users — which is the only way to see the unread
/// marker behave like a per-user thing before there are accounts. If it is unset the
/// program says so and exits rather than inventing an identity.
QString localActorAddress()
{
    const QString configured = qEnvironmentVariable("WAVE_ACTOR");
    if (!configured.isEmpty())
        return configured;

    // No identity is not a state the program can paper over: with one, the wave list
    // would be empty and the reason would not be visible anywhere.
    qCritical().noquote()
        << i18n("No local actor address configured. Set WAVE_ACTOR to something like 'me@example.net'.\n"
                "Stage 1 has no accounts yet; an address is needed because read state is keyed by actor\n"
                "(protocol §6) and a conversation's @host names its provider (§1.1).");
    return QString();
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

    const QString actorAddress = localActorAddress();
    if (actorAddress.isEmpty()) {
        return 2;
    }

    // The stores, constructed here and outliving the window. This is the whole of
    // ADR 0007's argument in one place: `waveshell` cannot open a database, and
    // everything below is either a store or the wiring between them.
    //
    // `EventStore::open()` recovers every projection from verified history before
    // returning, so a cache lost to a crash is rebuilt rather than trusted.
    const QString dataPath = dataDirectory();

    Wave::EventStore store(QDir(dataPath).filePath(QStringLiteral("wave.db")));
    if (const auto failure = store.open()) {
        qCritical().noquote() << i18n("Cannot open the wave database: %1", failure->reason);
        return 3;
    }

    // `local.db` is read state and the snapshot cache. It is a separate file because
    // §6 says read state is strictly local and never in the log — and it takes the
    // *directory* rather than a path so it cannot be paired with another
    // installation's `wave.db`.
    Wave::LocalStore local(dataPath);
    if (const auto failure = local.open()) {
        qCritical().noquote() << i18n("Cannot open local state: %1", failure->reason);
        return 4;
    }

    // The transport is the conversation model's way to reach the log. The window
    // never sees it: at stage 1 nothing is written from the UI yet, so it is here to
    // own the projections the source reads.
    Wave::LocalTransport transport(store);
    transport.setActor(Wave::Actor{actorAddress});

    Wave::StoreConversationSource source(store, &transport, local);
    source.setActor(Wave::Actor{actorAddress});

    // The write side. §7.1 says a batch carries no actor because the *envelope* is
    // authenticated; a local transport has no envelope, so the writer is told who it is
    // speaking for. Same identity the source reads as — two identities in one client
    // would mean writing as someone you cannot read.
    Wave::ConversationWriter writer(&transport);
    writer.setActor(Wave::Actor{actorAddress});

    Wave::MainWindow window(&source, &writer);
    // Only used to label an optimistic block before the host answers. The committed
    // block's author comes from the log.
    window.setLocalActor(Wave::Actor{actorAddress});
    window.show();

    if (parser.isSet(selfTestOption)) {
        return 0;
    }

    return app.exec();
}