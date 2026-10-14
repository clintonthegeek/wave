// SPDX-License-Identifier: GPL-3.0-or-later
#include <KAboutData>
#include <KLocalizedString>

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QIcon>
#include <QStandardPaths>
#include <QUrl>
#include <QTimer>
#include <QTextStream>

#include "wave/ConversationWriter.h"
#include "wave/EventStore.h"
#include "wave/EventSearchIndex.h"
#include "wave/LocalStore.h"
#include "wave/LocalTransport.h"
#include "wave/QueuedWaveTransport.h"
#include "wave/LogCache.h"
#include "wave/StoreConversationSource.h"
#include "wave/StoreConversationRecovery.h"
#include "wave/collabtext/CollabTextDocument.h"
#include "wave/collabtext/DurableIdentityAllocator.h"
#include "wave/shell/ShellWindow.h"
#include "wave/wire/WebSocketTransport.h"
#include "ConnectionProfile.h"
#include "ProfileCatalog.h"

#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>
#include <memory>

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

Wave::CollabTextAdapter::WriterIdentityFactory writerIdentityFactory(Wave::LocalStore &localState)
{
    return [&localState](const Wave::ConversationId &conversation,
                         const Wave::BlockId &block,
                         std::uint64_t epoch) -> CollabText::Crdt::SharedIdentityAllocator {
        const Wave::DocumentStream stream{conversation, block, Wave::DocumentPrimitive::Text,
                                          static_cast<qint64>(epoch)};
        auto identityResult = localState.documentProducerIdentity(stream);
        const auto *identity = std::get_if<Wave::DocumentProducerIdentity>(&identityResult);
        if (!identity)
            return {};
        const QByteArray actorId = identity->actorId;
        const auto nextCounter = identity->nextCounter;
        auto reserve = [&localState, stream, actorId](std::uint64_t count)
            -> Wave::CollabTextAdapter::DurableReserveResult {
            auto result = localState.reserveDocumentProducer(stream, count);
            if (const auto *range = std::get_if<Wave::ProducerReservation>(&result))
                return Wave::CollabTextAdapter::DurableCounterRange{range->actorId,
                                                                    range->firstCounter,
                                                                    range->count};
            return Wave::CollabTextAdapter::DurableAllocatorFailure{
                std::get<Wave::Failed>(result).reason};
        };
        auto observe = [&localState, stream, actorId](std::uint64_t counter) -> std::optional<QString> {
            if (const auto failure = localState.observeDocumentProducerCounter(stream, actorId, counter))
                return failure->reason;
            return std::nullopt;
        };
        QString error;
        auto allocator = Wave::CollabTextAdapter::DurableIdentityAllocator::create(
            actorId, nextCounter, std::move(reserve), std::move(observe), error);
        return allocator;
    };
}

QString displayName()
{
#ifdef WAVE_DEV_BUILD
    return i18n("Wave [Dev]");
#else
    return i18n("Wave");
#endif
}

/// The application data root. Interactive profiles use UUID subdirectories;
/// CLI/environment automation deliberately uses this legacy root directly.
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

/// The account for the legacy CLI/environment automation path. Interactive
/// clients receive their identity from the selected profile instead.
///
/// It is **not** a command-line option, on purpose. A `--user` would end up in shell history and
/// in `ps` output, and the address is half of a credential pair here; the socket mode adds
/// `WAVE_PASSWORD` for the other half, which has the same objection twice over.
QString localActorAddress()
{
    const QString configured = qEnvironmentVariable("WAVE_ACTOR");
    if (!configured.isEmpty())
        return configured;

    // Automation must provide an identity rather than silently using an empty
    // wave list under an invented account.
    qCritical().noquote()
        << i18n("No local actor address configured. Set WAVE_ACTOR to something like 'me@example.net'.\n"
                "An address is needed because read state is keyed by actor (protocol §6), a\n"
                "conversation's @host names its provider (§1.1), and from T-201 it is the account\n"
                "name §7.1's envelope authenticates.");
    return QString();
}

/// The host to talk to, or nothing for the stage-1 offline path.
///
/// `--server ws://host:port` and `WAVE_SERVER` are the same thing; the environment exists so a
/// developer can start two clients against one server without typing the flag twice, and the
/// option exists so the address appears in `--help` where somebody will look for it.
QString serverUrl(const QCommandLineParser &parser, const QCommandLineOption &option)
{
    if (parser.isSet(option))
        return parser.value(option);

    const QString configured = qEnvironmentVariable("WAVE_SERVER");
    return configured.isEmpty() ? QString() : configured;
}

struct ChosenProfile
{
    Wave::App::ConnectionProfile profile;
    QString password; // Transient; never part of ConnectionProfile or QSettings.
};

std::optional<ChosenProfile> chooseProfile(QWidget *parent, Wave::App::ProfileCatalog &catalog)
{
    using namespace Wave::App;
    QDialog dialog(parent);
    dialog.setWindowTitle(i18n("Connect to Wave"));
    dialog.setMinimumWidth(440);
    auto *layout = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;
    auto *profiles = new QComboBox(&dialog);
    profiles->addItem(i18n("New profile…"), QString());
    for (const ConnectionProfile &profile : catalog.profiles())
        profiles->addItem(profile.name + QStringLiteral(" — ") + profile.actorAddress, profile.id);
    auto *name = new QLineEdit(&dialog);
    auto *mode = new QComboBox(&dialog);
    mode->addItem(i18n("This device (local)"), true);
    mode->addItem(i18n("Wave server"), false);
    auto *actor = new QLineEdit(&dialog);
    actor->setPlaceholderText(i18n("alice@example.net"));
    auto *endpoint = new QLineEdit(&dialog);
    endpoint->setPlaceholderText(i18n("ws://127.0.0.1:8080"));
    auto *host = new QLineEdit(&dialog);
    host->setPlaceholderText(i18n("example.net"));
    auto *password = new QLineEdit(&dialog);
    password->setEchoMode(QLineEdit::Password);
    password->setPlaceholderText(i18n("Asked again each time you connect"));
    auto *endpointLabel = new QLabel(i18n("Server endpoint"), &dialog);
    auto *hostLabel = new QLabel(i18n("Conversation host"), &dialog);
    auto *passwordLabel = new QLabel(i18n("Password"), &dialog);
    form->addRow(i18n("Profile"), profiles);
    form->addRow(i18n("Name"), name);
    form->addRow(i18n("Connection"), mode);
    form->addRow(i18n("Account address"), actor);
    form->addRow(endpointLabel, endpoint);
    form->addRow(hostLabel, host);
    form->addRow(passwordLabel, password);
    layout->addLayout(form);
    auto *notice = new QLabel(i18n("Passwords are used only for this connection and are never saved."), &dialog);
    notice->setWordWrap(true);
    layout->addWidget(notice);
    auto *buttons = new QHBoxLayout;
    auto *connectButton = new QPushButton(i18n("Connect"), &dialog);
    connectButton->setDefault(true);
    auto *cancelButton = new QPushButton(i18n("Cancel"), &dialog);
    buttons->addStretch(1);
    buttons->addWidget(cancelButton);
    buttons->addWidget(connectButton);
    layout->addLayout(buttons);

    bool loading = false;
    const auto showProfile = [&] {
        if (loading)
            return;
        loading = true;
        const auto existing = catalog.profile(profiles->currentData().toString());
        name->setText(existing ? existing->name : QString());
        actor->setText(existing ? existing->actorAddress : QString());
        mode->setCurrentIndex(existing && !existing->local ? 1 : 0);
        endpoint->setText(existing ? existing->endpoint : QString());
        host->setText(existing ? existing->conversationHost : QString());
        password->clear();
        loading = false;
    };
    QObject::connect(profiles, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog, showProfile);
    const auto updateMode = [&] {
        const bool server = !mode->currentData().toBool();
        endpoint->setEnabled(server);
        host->setEnabled(server);
        password->setEnabled(server);
        endpointLabel->setEnabled(server);
        hostLabel->setEnabled(server);
        passwordLabel->setEnabled(server);
    };
    QObject::connect(mode, QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog, updateMode);
    QObject::connect(cancelButton, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(connectButton, &QPushButton::clicked, &dialog, [&] {
        const QString actorAddress = actor->text().trimmed();
        const bool local = mode->currentData().toBool();
        const QUrl endpointUrl(endpoint->text().trimmed());
        if (name->text().trimmed().isEmpty() || actorAddress.isEmpty()
            || (!local && (endpointUrl.scheme() != QStringLiteral("ws")
                           || endpointUrl.host().isEmpty() || !endpointUrl.userInfo().isEmpty()
                           || !endpointUrl.query().isEmpty() || !endpointUrl.fragment().isEmpty()
                           || host->text().trimmed().isEmpty()
                           || password->text().isEmpty()))) {
            QMessageBox::warning(&dialog, i18n("Connection details needed"),
                local ? i18n("Enter a profile name and account address.")
                      : i18n("Enter a profile name, account address, ws:// server endpoint without embedded credentials, conversation host, and password."));
            return;
        }
        ConnectionProfile profile;
        profile.id = profiles->currentData().toString();
        if (profile.id.isEmpty())
            profile.id = ProfileCatalog::newProfileId();
        profile.name = name->text().trimmed();
        profile.actorAddress = actorAddress;
        profile.endpoint = local ? QString() : endpointUrl.toString();
        profile.conversationHost = local ? QStringLiteral("waves.local") : host->text().trimmed();
        profile.local = local;
        if (const auto failure = catalog.save(profile)) {
            QMessageBox::warning(&dialog, i18n("Profile could not be saved"), *failure);
            return;
        }
        if (const auto failure = catalog.select(profile.id)) {
            QMessageBox::warning(&dialog, i18n("Profile could not be selected"), *failure);
            return;
        }
        dialog.setProperty("selectedProfileId", profile.id);
        dialog.accept();
    });
    const QString last = catalog.lastProfileId();
    const int lastIndex = profiles->findData(last);
    if (lastIndex > 0)
        profiles->setCurrentIndex(lastIndex);
    else
        showProfile();
    updateMode();
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    const QString id = dialog.property("selectedProfileId").toString();
    const auto profile = catalog.profile(id);
    if (!profile)
        return std::nullopt;
    ChosenProfile result{*profile, password->text()};
    password->clear();
    return result;
}

} // namespace

int main(int argc, char *argv[])
{
    // KDE's about-data version field expects a plain semantic version. Keep the
    // source/build identity available through the CLI without passing its Git
    // metadata through that parser.
    if (argc == 2 && QByteArray(argv[1]) == QByteArrayLiteral("--version")) {
        QTextStream(stdout) << QStringLiteral(WAVE_BUILD_ID) << '\n';
        return 0;
    }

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
    // T-204. Without it the client is stage 1: it is its own host, its `wave.db` is the log
    // and there is no network at all. With it, the server owns the canonical log and this
    // process is a cache that submits to it — the same window, the same document, a different
    // authority. The default is the offline one so a build with no server still runs.
    const QCommandLineOption serverOption(
        QStringLiteral("server"),
        i18n("Talk to this wave server over a WebSocket, e.g. ws://127.0.0.1:8080.\n"
             "Without it this client is its own host and no network is used."),
        i18n("url"));
    parser.addOption(serverOption);
    const QCommandLineOption openOption(QStringLiteral("open"),
        i18n("Open this conversation after it becomes available."), i18n("id"));
    const QCommandLineOption captureOption(QStringLiteral("capture"),
        i18n("Save the rendered window to a PNG file, then exit. Requires --open."), i18n("path"));
    parser.addOption(openOption);
    parser.addOption(captureOption);
    parser.process(app);
    if (parser.isSet(captureOption) && !parser.isSet(openOption)) {
        qCritical().noquote() << i18n("--capture requires --open with an authorized conversation id.");
        return 2;
    }

    QString actorAddress;
    QString host;
    QString password;
    QString authorityHost;
    QString sessionDataPath;
    std::unique_ptr<Wave::App::ProfileCatalog> catalog;
    std::optional<ChosenProfile> activeProfile;
    const QString configuredHost = serverUrl(parser, serverOption);
    const bool automation = !qEnvironmentVariable("WAVE_ACTOR").isEmpty()
        || !configuredHost.isEmpty() || !qEnvironmentVariable("WAVE_PASSWORD").isEmpty()
        || !qEnvironmentVariable("WAVE_HOST").isEmpty() || parser.isSet(selfTestOption)
        || parser.isSet(openOption) || parser.isSet(captureOption);
    if (automation) {
        actorAddress = localActorAddress();
        host = configuredHost;
        password = qEnvironmentVariable("WAVE_PASSWORD");
        authorityHost = qEnvironmentVariable("WAVE_HOST", QStringLiteral("waves.local"));
        sessionDataPath = dataDirectory(); // Preserve the pre-profile automation store.
    } else {
        const QString configRoot = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        QDir().mkpath(configRoot);
        catalog = std::make_unique<Wave::App::ProfileCatalog>(
            QDir(configRoot).filePath(QStringLiteral("profiles.ini")));
        activeProfile = chooseProfile(nullptr, *catalog);
        if (!activeProfile)
            return 0;
        actorAddress = activeProfile->profile.actorAddress;
        host = activeProfile->profile.local ? QString() : activeProfile->profile.endpoint;
        password = activeProfile->password;
        authorityHost = activeProfile->profile.conversationHost;
        sessionDataPath = *Wave::App::ProfileCatalog::dataDirectory(
            dataDirectory(), activeProfile->profile.id);
        QDir().mkpath(sessionDataPath);
    }
    if (actorAddress.isEmpty())
        return 2;

    if (!host.isEmpty() && password.isEmpty() && automation) {
        // Refused rather than connecting without one. `WebSocketTransport` would answer with
        // §7.3's constant refusal, which discloses nothing and tells the user nothing either —
        // and a window that looks logged in while every submission is refused is the least
        // diagnosable state this program has. The password comes from the environment rather
        // than the command line so it is not in `ps` output or shell history.
        qCritical().noquote()
            << i18n("A server was named with --server but WAVE_PASSWORD is not set.\n"
                    "The password is not a command-line option on purpose: anything given on the\n"
                    "command line is visible to every process on the machine and to shell history.");
        return 2;
    }

    std::optional<ChosenProfile> nextProfile;
    while (true) {
    // The stores, constructed here and outliving the window. This is the whole of
    // ADR 0007's argument in one place: `waveshell` cannot open a database, and
    // everything below is either a store or the wiring between them.
    //
    // `EventStore::open()` recovers every projection from verified history before
    // returning, so a cache lost to a crash is rebuilt rather than trusted.
    const QString dataPath = sessionDataPath;

    Wave::EventStore store(QDir(dataPath).filePath(QStringLiteral("wave.db")));
    // `local.db` is read state and the snapshot cache. It is a separate file because
    // §6 says read state is strictly local and never in the log — and it takes the
    // *directory* rather than a path so it cannot be paired with another
    // installation's `wave.db`.
    Wave::LocalStore localState(dataPath);
    if (const auto failure = localState.open()) {
        qCritical().noquote() << i18n("Cannot open local state: %1", failure->reason);
        return 4;
    }

    const auto writerIdentity = writerIdentityFactory(localState);
    const Wave::CollabTextAdapter::LocalHistoryLoad loadLocalHistory = [&localState](
        const Wave::ConversationId &conversation, const Wave::BlockId &block, std::uint64_t epoch,
        QByteArray &snapshot, QString &error) {
        const Wave::DocumentStream stream{conversation, block, Wave::DocumentPrimitive::Text,
                                          static_cast<qint64>(epoch)};
        auto result = localState.documentLocalHistory(stream);
        if (const auto *failure = std::get_if<Wave::Failed>(&result)) {
            error = failure->reason;
            return false;
        }
        snapshot = std::get<QByteArray>(result);
        return true;
    };
    const Wave::CollabTextAdapter::LocalHistorySave saveLocalHistory = [&localState](
        const Wave::ConversationId &conversation, const Wave::BlockId &block, std::uint64_t epoch,
        const QByteArray &snapshot, QString &error) {
        const Wave::DocumentStream stream{conversation, block, Wave::DocumentPrimitive::Text,
                                          static_cast<qint64>(epoch)};
        if (const auto failure = localState.saveDocumentLocalHistory(stream, snapshot)) {
            error = failure->reason;
            return false;
        }
        return true;
    };
    store.setDocumentFactory([writerIdentity, loadLocalHistory, saveLocalHistory](const Wave::ConversationId &conversation) {
        return std::make_unique<Wave::CollabTextAdapter::CollabTextDocument>(
            conversation, 1, writerIdentity, loadLocalHistory, saveLocalHistory);
    });
    const QString hostProducerDirectory = QDir(dataPath).filePath(QStringLiteral("document-producers"));
    QDir().mkpath(hostProducerDirectory);
    Wave::LocalStore hostProducerState(hostProducerDirectory);
    if (const auto failure = hostProducerState.open()) {
        qCritical().noquote() << i18n("Cannot open host document producer state: %1", failure->reason);
        return 4;
    }
    const auto hostWriterIdentity = writerIdentityFactory(hostProducerState);
    const Wave::CollabTextAdapter::LocalHistoryLoad loadHostHistory = [&hostProducerState](
        const Wave::ConversationId &conversation, const Wave::BlockId &block, std::uint64_t epoch,
        QByteArray &snapshot, QString &error) {
        const Wave::DocumentStream stream{conversation, block, Wave::DocumentPrimitive::Text,
                                          static_cast<qint64>(epoch)};
        auto result = hostProducerState.documentLocalHistory(stream);
        if (const auto *failure = std::get_if<Wave::Failed>(&result)) {
            error = failure->reason;
            return false;
        }
        snapshot = std::get<QByteArray>(result);
        return true;
    };
    const Wave::CollabTextAdapter::LocalHistorySave saveHostHistory = [&hostProducerState](
        const Wave::ConversationId &conversation, const Wave::BlockId &block, std::uint64_t epoch,
        const QByteArray &snapshot, QString &error) {
        const Wave::DocumentStream stream{conversation, block, Wave::DocumentPrimitive::Text,
                                          static_cast<qint64>(epoch)};
        if (const auto failure = hostProducerState.saveDocumentLocalHistory(stream, snapshot)) {
            error = failure->reason;
            return false;
        }
        return true;
    };
    store.setHostDocumentFactory([hostWriterIdentity, loadHostHistory, saveHostHistory](const Wave::ConversationId &conversation) {
        return std::make_unique<Wave::CollabTextAdapter::CollabTextDocument>(
            conversation, 1, hostWriterIdentity, loadHostHistory, saveHostHistory);
    });
    if (const auto failure = store.open()) {
        qCritical().noquote() << i18n("Cannot open the wave database: %1", failure->reason);
        return 3;
    }

    // T-204: **the transport is a choice, and the choice lives here.** Everything below this
    // point is identical either way: the same `LogCache` read model, the same
    // `ConversationSource`, the same `ConversationWriter`, the same window. That is the claim
    // T-003 made about `WaveTransport` and T-202 earned the right to test — and the reason
    // this function may branch on a transport is that it *is* construction policy. No
    // conversation-model or widget code below is allowed to ask which one it got.
    //
    // The cache is constructed first and unconditionally, because it is the read model in both
    // modes and it is what the source reads. Passing it to `LocalTransport` is what makes the
    // offline mode share one projection rather than growing a second.
    Wave::LogCache cache(store);

    std::unique_ptr<Wave::WaveTransport> transport;
    if (host.isEmpty()) {
        auto offline = std::make_unique<Wave::LocalTransport>(store, &cache);
        offline->setActor(Wave::Actor{actorAddress});
        transport = std::move(offline);
    } else {
        auto socket = std::make_unique<Wave::Wire::WebSocketTransport>(QUrl(host));
        socket->setCredentials(Wave::Actor{actorAddress}, password);
        // The cache fills from whatever transport it is given and does not know which. The
        // order matters: the source is attached *before* `catchUp`, so an event that arrives
        // during catch-up invalidates a listener that already exists.
        transport = std::move(socket);
    }

    Wave::QueuedWaveTransport queuedTransport(*transport, localState,
        Wave::Actor{actorAddress}, host.isEmpty() ? nullptr : &cache);
    if (!host.isEmpty())
        cache.setSource(&queuedTransport);

    Wave::StoreConversationSource source(store, &cache, &queuedTransport, localState);
    source.setActor(Wave::Actor{actorAddress});

    // The write side. §7.1 says a batch carries no actor because the *envelope* is
    // authenticated; the writer is still told who it is speaking for, because it also assembles
    // the operation and needs an identity to author it locally. Same identity the source reads
    // as — two identities in one client would mean writing as someone you cannot read.
    Wave::ConversationWriter writer(&queuedTransport);
    writer.setActor(Wave::Actor{actorAddress});
    // Both hosted and local clients mint document updates through their own verified
    // cache prefix. The server assigns the canonical sequence and validates each update.
    writer.setTextUpdateFactory([&cache](const Wave::ConversationId &conversation,
                                         const Wave::BlockId &block,
                                         Wave::Revision revision,
                                         const QString &body) {
        return cache.createTextReplacementUpdate(conversation, block, revision, body);
    });

    std::unique_ptr<Wave::EventSearchIndex> localSearch;
    Wave::StoreConversationRecovery recovery(localState, &queuedTransport);
    Wave::ConversationSearch *search = nullptr;
    if (host.isEmpty()) {
        localSearch = std::make_unique<Wave::EventSearchIndex>(store, Wave::Actor{actorAddress});
        search = localSearch.get();
    } else {
        search = static_cast<Wave::Wire::WebSocketTransport *>(transport.get());
    }
    Wave::MainWindow window(&source, &writer);
    window.setAccountSwitchAvailable(catalog != nullptr);
    if (!host.isEmpty())
        window.setAttachmentTransfer(static_cast<Wave::Wire::WebSocketTransport *>(transport.get()));
    window.setSearchSource(search);
    window.setRecoverySource(&recovery);
    window.setAuthorityStatusSource(&queuedTransport, host.isEmpty()
                                        ? Wave::AuthorityLocation::ThisDevice
                                        : Wave::AuthorityLocation::Server);
    // Only used to label an optimistic block before the host answers. The committed
    // block's author comes from the log.
    window.setLocalActor(Wave::Actor{actorAddress});
    window.setConversationHost(Wave::Host{authorityHost});
    window.setWindowTitle(i18n("%1 — %2", window.windowTitle(), actorAddress));
    window.show();

    if (catalog) {
        QObject::connect(&window, &Wave::MainWindow::switchAccountRequested, &window, [&] {
            nextProfile = chooseProfile(&window, *catalog);
            if (nextProfile)
                app.exit(77); // Let this session's stores and transports destruct before reopening.
        });
    }

    if (!host.isEmpty()) {
        // The only mode-specific call left, and it is here because this function is construction
        // policy. `connectToHost()` is on `WaveTransport`? No — deliberately not: opening a
        // socket is a transport's business and the seam says so. Hence the cast, confined to
        // the one place allowed to know what transport it built.
        static_cast<Wave::Wire::WebSocketTransport *>(transport.get())->connectToHost();
        // The cache asks when the host announces membership (§9.3), which arrives with
        // the session. There is no id to hand it here: a fresh client has none.
    }

    // Automation uses the same authenticated cache and real window as interactive use.
    // Wait for content rather than taking a screenshot before the socket has answered.
    QTimer openTimer;
    bool openedRequested = false;
    QList<QRect> captureGeometry;
    qint64 captureSequence = -1;
    int stableCaptureFrames = 0;
    if (parser.isSet(openOption)) {
        const Wave::ConversationId requested{parser.value(openOption)};
        openTimer.setInterval(50);
        QObject::connect(&openTimer, &QTimer::timeout, &window, [&, requested] {
            if (parser.isSet(captureOption) && !host.isEmpty()
                && transport->connectionState() != Wave::ConnectionState::Online)
                return;
            const auto view = source.conversation(requested);
            if (!view || (parser.isSet(captureOption)
                          && (view->threads.isEmpty() || view->threads.first().blocks.isEmpty())))
                return;
            if (!openedRequested) {
                window.openConversationIn(requested);
                openedRequested = true;
                if (!parser.isSet(captureOption))
                    openTimer.stop();
                return;
            }
            // Showing a document schedules several layout/row-height passes.
            // Capture only after the actual geometry and accepted sequence settle.
            QList<QRect> geometry;
            for (QWidget *widget : window.findChildren<QWidget *>()) {
                if (widget->isVisible())
                    geometry.append(widget->geometry());
            }
            if (geometry != captureGeometry || captureSequence != view->lastActivity.value) {
                captureGeometry = geometry;
                captureSequence = view->lastActivity.value;
                stableCaptureFrames = 0;
                return;
            }
            if (++stableCaptureFrames < 3)
                return;
            openTimer.stop();
            const bool saved = window.grab().save(parser.value(captureOption), "PNG");
            if (!saved)
                qCritical().noquote() << i18n("Could not save the window capture.");
            app.exit(saved ? 0 : 5);
        });
        openTimer.start();
        if (parser.isSet(captureOption)) {
            QTimer::singleShot(30000, &window, [&] {
                qCritical().noquote() << i18n("Timed out waiting for the conversation to render.");
                app.exit(6);
            });
        }
    }

    if (parser.isSet(selfTestOption)) {
        return 0;
    }

    const int result = app.exec();
    if (result != 77 || !nextProfile)
        return result;
    activeProfile = std::move(nextProfile);
    nextProfile.reset();
    actorAddress = activeProfile->profile.actorAddress;
    host = activeProfile->profile.local ? QString() : activeProfile->profile.endpoint;
    password = activeProfile->password;
    authorityHost = activeProfile->profile.conversationHost;
    sessionDataPath = *Wave::App::ProfileCatalog::dataDirectory(
        dataDirectory(), activeProfile->profile.id);
    QDir().mkpath(sessionDataPath);
    }
}
