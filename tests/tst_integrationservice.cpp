#include <QtTest>

#include "integration/ExternalGameContext.h"
#include "integration/IntegrationProtocol.h"
#include "integration/IntegrationService.h"
#include "integration/LocalPeer.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QTimeZone>
#include <QtEndian>

class IntegrationServiceTest : public QObject
{
    Q_OBJECT
private slots:
    void handshakeActionsAndStatus();
    void incompatibleHandshakeCloses();
    void lifecycleSyncAndDisconnectExpiry();
    void externalIdentityRequiresProcessOrSafeGamePath();
    void unknownStartedProcessIdKeepsTheSession();
    void startedFileActionIdentifiesOnlyItsOwnWindow();
    void storeUrlLaunchIdentifiesAProcessStartedInItsFolder();
    void storeUrlLaunchAcceptsThePluginsOwnMessages();
    void steamLaunchCasesStayStrictAndAreExplained();
    void snapshotOnlySteamRestartMatchesTheGame();
    void reusedLauncherPidCannotAuthorizeCapture();
    void processIdentityRequiresAStartedSession();
    void helperFromTheGamesFolderIsNeverAuthorized();
    void withdrawnAuthorizationIsNotRetainedByTheFolder();
    void lifecycleLogLinesAreSafeAndBounded();
    void sessionChangesAreReexplainedForTheSameProcess();
    void diagnosticLogBudgetBoundsEachWindow();
    void clearingAnUnknownSourceIsNotAChange();
    void xboxShellFallbackStaysNarrow();
    void overlappingPlayniteReconnectKeepsLiveState();
    void handlerDisconnectDuringBufferedFramesIsSafe();
    void sessionsPerSourceAreCappedOldestFirst();
    void relaunchingAGameEndsItsEarlierSession();
    void pipeClientsAreIdentifiedByProcessPath();
};

namespace
{
void sendObject(QLocalSocket &socket, const QJsonObject &object)
{
    QString error;
    const QByteArray frame = integration::encodeFrame(object, error);
    QVERIFY2(!frame.isEmpty(), qPrintable(error));
    QCOMPARE(socket.write(frame), frame.size());
    socket.flush();
}

bool takeObject(QLocalSocket &socket, QJsonObject &object)
{
    if (socket.bytesAvailable() < 4 && !socket.waitForReadyRead(10))
        return false;
    const QByteArray prefix = socket.peek(4);
    const quint32 size = qFromLittleEndian<quint32>(prefix.constData());
    if (size == 0 || size > integration::MaximumPayloadBytes)
        return false;
    if (socket.bytesAvailable() < 4 + size)
        socket.waitForReadyRead(10);
    if (socket.bytesAvailable() < 4 + size)
        return false;
    socket.read(4);
    QJsonParseError error;
    const QByteArray payload = socket.read(size);
    const QJsonDocument document = QJsonDocument::fromJson(payload, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return false;
    }
    object = document.object();
    return true;
}

// A real GameHQ.exe instance already listening on the production pipe name
// would otherwise make these tests bind (or connect) to the wrong server.
QString testServerName()
{
    return QStringLiteral("GameHQ.Local.Test.%1").arg(QCoreApplication::applicationPid());
}

QJsonObject hello(int minimum = 1, int maximum = 1,
                  const QString &client = QStringLiteral("GameHQ.Test"))
{
    return {
        { QStringLiteral("type"), QStringLiteral("hello") },
        { QStringLiteral("client"), client },
        { QStringLiteral("clientVersion"), QStringLiteral("1.2.3") },
        { QStringLiteral("protocolMin"), minimum },
        { QStringLiteral("protocolMax"), maximum },
        { QStringLiteral("requestId"), QStringLiteral("hello-1") }
    };
}
}

void IntegrationServiceTest::handshakeActionsAndStatus()
{
    IntegrationService service(QStringLiteral("9.8.7"));
    QString error;
    const QString name = testServerName();
    QVERIFY2(service.start(error, name), qPrintable(error));
    QLocalSocket client;
    client.connectToServer(name);
    QVERIFY(client.waitForConnected(1000));

    sendObject(client, { { QStringLiteral("type"), QStringLiteral("status.request") },
                         { QStringLiteral("requestId"), QStringLiteral("before") } });
    QJsonObject reply;
    QTRY_VERIFY_WITH_TIMEOUT(client.bytesAvailable() >= 4, 1000);
    QVERIFY(takeObject(client, reply));
    QCOMPARE(reply.value(QStringLiteral("code")).toString(), QStringLiteral("not_handshaken"));

    sendObject(client, hello());
    QTRY_VERIFY_WITH_TIMEOUT(client.bytesAvailable() >= 4, 1000);
    QVERIFY(takeObject(client, reply));
    QCOMPARE(reply.value(QStringLiteral("type")).toString(), QStringLiteral("hello.ack"));
    QCOMPARE(reply.value(QStringLiteral("appVersion")).toString(), QStringLiteral("9.8.7"));
    QCOMPARE(reply.value(QStringLiteral("protocolSelected")).toInt(), 1);
    QCOMPARE(reply.value(QStringLiteral("requestId")).toString(), QStringLiteral("hello-1"));

    bool activated = false;
    connect(&service, &IntegrationService::activateRequested,
            this, [&activated] { activated = true; });
    sendObject(client, { { QStringLiteral("type"), QStringLiteral("app.activate") },
                         { QStringLiteral("requestId"), QStringLiteral("activate-1") } });
    QTRY_VERIFY_WITH_TIMEOUT(activated, 1000);
    QTRY_VERIFY_WITH_TIMEOUT(client.bytesAvailable() >= 4, 1000);
    QVERIFY(takeObject(client, reply));
    QCOMPARE(reply.value(QStringLiteral("type")).toString(), QStringLiteral("ack"));
    QCOMPARE(reply.value(QStringLiteral("requestId")).toString(), QStringLiteral("activate-1"));

    sendObject(client, { { QStringLiteral("type"), QStringLiteral("status.request") } });
    QTRY_VERIFY_WITH_TIMEOUT(client.bytesAvailable() >= 4, 1000);
    QVERIFY(takeObject(client, reply));
    QCOMPARE(reply.value(QStringLiteral("type")).toString(), QStringLiteral("status.response"));
    QCOMPARE(reply.value(QStringLiteral("externalGameCount")).toInt(), 0);
}

void IntegrationServiceTest::incompatibleHandshakeCloses()
{
    IntegrationService service(QStringLiteral("9.8.7"));
    QString error;
    const QString name = testServerName();
    QVERIFY2(service.start(error, name), qPrintable(error));
    QLocalSocket client;
    client.connectToServer(name);
    QVERIFY(client.waitForConnected(1000));
    sendObject(client, hello(2, 3));
    QJsonObject reply;
    QTRY_VERIFY_WITH_TIMEOUT(client.bytesAvailable() >= 4, 1000);
    QVERIFY(takeObject(client, reply));
    QCOMPARE(reply.value(QStringLiteral("code")).toString(),
             QStringLiteral("protocol_incompatible"));
    QTRY_COMPARE_WITH_TIMEOUT(client.state(), QLocalSocket::UnconnectedState, 1000);
}

void IntegrationServiceTest::lifecycleSyncAndDisconnectExpiry()
{
    IntegrationService service(QStringLiteral("9.8.7"), nullptr, 50);
    QString error;
    const QString name = testServerName();
    QVERIFY2(service.start(error, name), qPrintable(error));
    QLocalSocket client;
    client.connectToServer(name);
    QVERIFY(client.waitForConnected(1000));
    sendObject(client, hello(1, 1, QStringLiteral("GameHQ.Playnite")));
    QJsonObject reply;
    QTRY_VERIFY_WITH_TIMEOUT(client.bytesAvailable() >= 4, 1000);
    QVERIFY(takeObject(client, reply));

    sendObject(client, {
        { QStringLiteral("type"), QStringLiteral("playnite.game.started") },
        { QStringLiteral("sessionId"), QStringLiteral("session-a") },
        { QStringLiteral("playniteGameId"), QStringLiteral("game-a") },
        { QStringLiteral("name"), QStringLiteral("Example") },
        { QStringLiteral("startedProcessId"), 1234 }
    });
    QTRY_COMPARE_WITH_TIMEOUT(service.externalContext()->sessionCount(), 1, 1000);
    QTRY_VERIFY_WITH_TIMEOUT(client.bytesAvailable() >= 4, 1000);
    QVERIFY(takeObject(client, reply));

    sendObject(client, {
        { QStringLiteral("type"), QStringLiteral("playnite.state.sync") },
        { QStringLiteral("games"), QJsonArray{} }
    });
    QTRY_COMPARE_WITH_TIMEOUT(service.externalContext()->sessionCount(), 0, 1000);
    QTRY_VERIFY_WITH_TIMEOUT(client.bytesAvailable() >= 4, 1000);
    QVERIFY(takeObject(client, reply));

    sendObject(client, {
        { QStringLiteral("type"), QStringLiteral("playnite.game.started") },
        { QStringLiteral("sessionId"), QStringLiteral("session-b") },
        { QStringLiteral("name"), QStringLiteral("Example Two") }
    });
    QTRY_COMPARE_WITH_TIMEOUT(service.externalContext()->sessionCount(), 1, 1000);
    client.abort();
    QTRY_COMPARE_WITH_TIMEOUT(service.externalContext()->sessionCount(), 0, 1000);
}

// Playnite reports PID 0 when it cannot identify the started process; the
// session must survive (and authorize nothing by PID), not reject the message.
void IntegrationServiceTest::unknownStartedProcessIdKeepsTheSession()
{
    integration::ExternalGameContext context;
    QString error;
    QVERIFY2(context.upsert(QStringLiteral("GameHQ.Playnite"), {
        { QStringLiteral("sessionId"), QStringLiteral("session-zero") },
        { QStringLiteral("name"), QStringLiteral("Local Exe Game") },
        { QStringLiteral("installDirectory"), QStringLiteral("C:/Games/LocalExe") },
        { QStringLiteral("startedProcessId"), 0 }
    }, QStringLiteral("started"), error), qPrintable(error));
    QCOMPARE(context.sessionCount(), 1);
    QVERIFY(context.launchedSessions().isEmpty());
    auto noDescendant = [](quint32, quint32) { return false; };
    QCOMPARE(context.matchForeground(0, QString(), false, noDescendant).confidence,
             integration::MatchConfidence::None);
    QCOMPARE(context.matchForeground(42, QStringLiteral("C:/Games/LocalExe/game.exe"),
                                     true, noDescendant).confidence,
             integration::MatchConfidence::InstallDirectory);

    QVERIFY2(context.replaceSource(QStringLiteral("GameHQ.Playnite"), QJsonArray{
        QJsonObject{ { QStringLiteral("sessionId"), QStringLiteral("s1") },
                     { QStringLiteral("startedProcessId"), 0 } },
        QJsonObject{ { QStringLiteral("sessionId"), QStringLiteral("s2") },
                     { QStringLiteral("startedProcessId"), 77 } } }, error),
             qPrintable(error));
    QCOMPARE(context.sessionCount(), 2);
    QVERIFY(!context.upsert(QStringLiteral("GameHQ.Playnite"), {
        { QStringLiteral("sessionId"), QStringLiteral("bad") },
        { QStringLiteral("startedProcessId"), -1 } }, QStringLiteral("started"), error));
}

void IntegrationServiceTest::startedFileActionIdentifiesOnlyItsOwnWindow()
{
    integration::ExternalGameContext context;
    const QString source = QStringLiteral("GameHQ.Playnite");
    const QString game = QStringLiteral("C:/Games/Example/Bin/Game.exe");
    QJsonObject session{
        { QStringLiteral("sessionId"), QStringLiteral("file-action") },
        { QStringLiteral("installDirectory"), QStringLiteral("C:/Games/Example") },
        { QStringLiteral("launchExecutable"), game },
        { QStringLiteral("startedProcessId"), 0 }
    };
    const auto match = [&](quint32 pid, const QString& path) {
        return context.matchForeground(pid, path, false, {});
    };
    QString error;
    QVERIFY(context.upsert(source, session, QStringLiteral("starting"), error));
    QVERIFY(!match(99, game).authorizesWindowedCapture());
    QVERIFY(context.upsert(source, session, QStringLiteral("started"), error));
    QCOMPARE(match(99, game.toLower()).confidence, integration::MatchConfidence::LaunchExecutable);
    QVERIFY(match(99, game).authorizesWindowedCapture());
    QVERIFY(!match(0, game).authorizesWindowedCapture());
    QVERIFY(!match(99, QStringLiteral("C:/Games/Other/Bin/Game.exe")).authorizesWindowedCapture());
    QVERIFY(!match(99, QStringLiteral("C:/Games/Example/Bin/Helper.exe")).authorizesWindowedCapture());
    auto other = session;
    other[QStringLiteral("sessionId")] = QStringLiteral("other-launch");
    QVERIFY(context.upsert(source, other, QStringLiteral("started"), error));
    QVERIFY(!match(99, game).authorizesWindowedCapture());
    QVERIFY(context.remove(source, QStringLiteral("other-launch")));
    session[QStringLiteral("startedProcessId")] = 123;
    QVERIFY(context.upsert(source, session, QStringLiteral("started"), error));
    QVERIFY(!match(99, game).authorizesWindowedCapture());
    // A relaunched game keeps its weaker install-directory identity.
    QCOMPARE(context.matchForeground(99, game, true, {}).confidence,
             integration::MatchConfidence::InstallDirectory);
    QCOMPARE(match(123, game).confidence, integration::MatchConfidence::ExactProcess);
    session[QStringLiteral("startedProcessId")] = 0;
    session[QStringLiteral("installDirectory")] = QStringLiteral("C:/");
    QVERIFY(context.replaceSource(source, QJsonArray{session}, error));
    QVERIFY(!match(99, game).authorizesWindowedCapture());
    session[QStringLiteral("installDirectory")] = QStringLiteral("C:/Games/Other");
    QVERIFY(context.replaceSource(source, QJsonArray{session}, error));
    QVERIFY(!match(99, game).authorizesWindowedCapture());
    context.clearSource(source);
    QVERIFY(!match(99, game).authorizesWindowedCapture());
}

// #43: Playnite starts a Steam game through a steam:// URL, so it reports
// neither the game's process nor an executable. A windowed game started inside
// the install folder during that launch is the game; nothing older is.
namespace
{
// The processes GameHQ can see, as both lookups report them.
struct ProcessWorld
{
    QHash<quint32, integration::ReportedProcess> facts;
    QHash<quint32, quint32> parents;
    mutable int listings = 0;

    void run(quint32 pid, const QString &path, const QDateTime &started, quint32 parent)
    {
        integration::ReportedProcess process;
        process.running = true;
        process.executablePath = path;
        process.startedUtc = started;
        facts.insert(pid, process);
        parents.insert(pid, parent);
    }
    void exit(quint32 pid)
    {
        facts.remove(pid);
        parents.remove(pid);
    }
    integration::ProcessLookup lookup() const
    {
        return [this](quint32 pid) { return facts.value(pid); };
    }
    // Like GameDetector's process snapshot, this knows only parent numbers.
    auto descendants() const
    {
        return [this](quint32 child, quint32 ancestor) {
            for (quint32 pid = parents.value(child), depth = 0; pid && depth < 16;
                 pid = parents.value(pid), ++depth) {
                if (pid == ancestor)
                    return true;
            }
            return false;
        };
    }
    integration::ProcessListLookup list() const
    {
        return [this] {
            ++listings;
            QList<integration::RunningProcess> processes;
            for (auto it = facts.cbegin(); it != facts.cend(); ++it)
                processes.append({ it.key(), parents.value(it.key()), it->executablePath });
            return processes;
        };
    }
    integration::ExternalGameMatch match(const integration::ExternalGameContext &context,
                                         quint32 pid) const
    {
        const auto process = facts.value(pid);
        return context.matchForeground(pid, process.executablePath, false, descendants(),
                                       process.startedUtc, lookup(), list());
    }
};

// A store client outside the game's folder started pid, as Steam starts a
// game it launches.
ProcessWorld startedByStore(quint32 pid, const QString &storeClient)
{
    ProcessWorld world;
    world.run(9000, storeClient, QDateTime(QDate(2026, 1, 1), QTime(0, 0), QTimeZone::UTC), 4);
    world.run(pid, QString(), QDateTime(), 9000);
    return world;
}
} // namespace

void IntegrationServiceTest::storeUrlLaunchIdentifiesAProcessStartedInItsFolder()
{
    integration::ExternalGameContext context;
    const QString source = QStringLiteral("GameHQ.Playnite");
    const QString game = QStringLiteral("D:/Steam/steamapps/common/Example/example_win64.exe");
    const QDateTime starting = QDateTime(QDate(2026, 11, 28), QTime(1, 0, 0), QTimeZone::UTC);
    QJsonObject session{
        { QStringLiteral("sessionId"), QStringLiteral("steam-launch") },
        { QStringLiteral("installDirectory"), QStringLiteral("D:/Steam/steamapps/common/Example") },
        { QStringLiteral("occurredAtUtc"), starting.toString(Qt::ISODate) }
    };
    ProcessWorld world = startedByStore(99, QStringLiteral("D:/Steam/steam.exe"));
    const auto match = [&](quint32 pid, const QString& path, const QDateTime& started) {
        return context.matchForeground(pid, path, false, {}, started, world.lookup(), world.list());
    };
    QString error;
    QVERIFY(context.upsert(source, session, QStringLiteral("starting"), error));
    QVERIFY(!match(99, game, starting.addSecs(20)).authorizesWindowedCapture());
    session[QStringLiteral("occurredAtUtc")] = starting.addSecs(40).toString(Qt::ISODate);
    QVERIFY(context.upsert(source, session, QStringLiteral("started"), error));

    QCOMPARE(match(99, game, starting.addSecs(20)).confidence,
             integration::MatchConfidence::LaunchedInstallDirectory);
    QVERIFY(match(99, game, starting.addSecs(20)).authorizesWindowedCapture());
    // A process already running before the launch, an unknown start time, a
    // path outside the folder or a missing pid never authorise.
    QVERIFY(!match(99, game, starting.addSecs(-600)).authorizesWindowedCapture());
    QVERIFY(!match(99, game, QDateTime()).authorizesWindowedCapture());
    QVERIFY(!match(99, QStringLiteral("D:/Steam/steam.exe"), starting.addSecs(20))
                 .authorizesWindowedCapture());
    QVERIFY(!match(0, game, starting.addSecs(20)).authorizesWindowedCapture());
    // A bundled tool opened long after the launch is not the launched game.
    QVERIFY(!match(99, game, starting.addSecs(3600)).authorizesWindowedCapture());

    // A reconnect snapshot keeps the launch time it already knew.
    QJsonObject snapshot = session;
    snapshot.remove(QStringLiteral("occurredAtUtc"));
    QVERIFY(context.replaceSource(source, QJsonArray{snapshot}, error));
    QVERIFY(match(99, game, starting.addSecs(20)).authorizesWindowedCapture());

    // Two running sessions sharing the folder are ambiguous.
    QJsonObject other = session;
    other[QStringLiteral("sessionId")] = QStringLiteral("second-launch");
    QVERIFY(context.upsert(source, other, QStringLiteral("started"), error));
    QVERIFY(!match(99, game, starting.addSecs(20)).authorizesWindowedCapture());
    QVERIFY(context.remove(source, QStringLiteral("second-launch")));

    // A coarse library root vouches for nothing below it.
    QJsonObject coarse = session;
    coarse[QStringLiteral("installDirectory")] = QStringLiteral("D:/Steam");
    QVERIFY(context.replaceSource(source, QJsonArray{coarse}, error));
    QVERIFY(!match(99, game, starting.addSecs(20)).authorizesWindowedCapture());
    QVERIFY(context.replaceSource(source, QJsonArray{session}, error));

    // A launch that named its process or executable keeps the stricter rules:
    // a named process still running outside the folder contradicts it (one
    // that has exited is the #43 launch stub, accepted above).
    session[QStringLiteral("startedProcessId")] = 123;
    QVERIFY(context.upsert(source, session, QStringLiteral("started"), error));
    world.run(123, QStringLiteral("C:/Tools/tool.exe"), starting, 9000);
    QVERIFY(!match(99, game, starting.addSecs(20)).authorizesWindowedCapture());
    world.exit(123);
    session[QStringLiteral("startedProcessId")] = 0;
    session[QStringLiteral("launchExecutable")] = game;
    QVERIFY(context.upsert(source, session, QStringLiteral("started"), error));
    QVERIFY(!match(99, QStringLiteral("D:/Steam/steamapps/common/Example/helper.exe"),
                   starting.addSecs(20)).authorizesWindowedCapture());
}

void IntegrationServiceTest::externalIdentityRequiresProcessOrSafeGamePath()
{
    integration::ExternalGameContext context;
    QString error;
    QVERIFY(context.upsert(QStringLiteral("GameHQ.Playnite"), {
        { QStringLiteral("sessionId"), QStringLiteral("session-a") },
        { QStringLiteral("playniteGameId"), QStringLiteral("game-a") },
        { QStringLiteral("name"), QStringLiteral("Trusted Title") },
        { QStringLiteral("installDirectory"), QStringLiteral("C:/Games/Trusted") },
        { QStringLiteral("startedProcessId"), 55 }
    }, QStringLiteral("started"), error));

    auto noDescendant = [](quint32, quint32) { return false; };
    const auto exact = context.matchForeground(
        55, QStringLiteral("C:/Unrelated/browser.exe"), false, noDescendant);
    QCOMPARE(exact.confidence, integration::MatchConfidence::ExactProcess);
    QVERIFY(exact.authorizesWindowedCapture());

    const auto descendant = context.matchForeground(
        77, QStringLiteral("C:/Unrelated/child.exe"), false,
        [](quint32 child, quint32 ancestor) { return child == 77 && ancestor == 55; });
    QCOMPARE(descendant.confidence, integration::MatchConfidence::DescendantProcess);
    QVERIFY(descendant.authorizesWindowedCapture());

    const auto nameOnly = context.matchForeground(
        99, QStringLiteral("C:/Unrelated/browser.exe"), false, noDescendant);
    QCOMPARE(nameOnly.confidence, integration::MatchConfidence::None);

    const auto pathWithoutGameGate = context.matchForeground(
        99, QStringLiteral("C:/Games/Trusted/game.exe"), false, noDescendant);
    QCOMPARE(pathWithoutGameGate.confidence, integration::MatchConfidence::None);
    const auto safePath = context.matchForeground(
        99, QStringLiteral("C:/Games/Trusted/game.exe"), true, noDescendant);
    QCOMPARE(safePath.confidence, integration::MatchConfidence::InstallDirectory);
    QVERIFY(!safePath.authorizesWindowedCapture());

    // relativeFilePath() returns an absolute path for another drive; that must
    // never count as "inside" the install directory.
    const auto crossDrive = context.matchForeground(
        99, QStringLiteral("D:/Other/game.exe"), true, noDescendant);
    QCOMPARE(crossDrive.confidence, integration::MatchConfidence::None);
}

// #43 with the exact shapes GameHQ.Playnite 0.4.14 sends: .NET round-trip
// ("o") UTC times with seven fractional digits, Windows paths as Playnite
// stores them (backslashes, trailing separator, any letter case), no pid and
// no executable for a steam:// launch, then a reconnect snapshot.
void IntegrationServiceTest::storeUrlLaunchAcceptsThePluginsOwnMessages()
{
    integration::ExternalGameContext context;
    const QString source = QStringLiteral("GameHQ.Playnite");
    const QDateTime starting = QDateTime(QDate(2026, 11, 28), QTime(1, 0, 0), QTimeZone::UTC);
    const auto dotNet = [](const QDateTime& time) {
        return time.toUTC().toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss.zzz")) + QStringLiteral("4567Z");
    };
    QJsonObject message{
        { QStringLiteral("sessionId"), QStringLiteral("6f1c2a52-6e0b-4f5e-9a51-1b2f9c0d7e11") },
        { QStringLiteral("playniteGameId"), QStringLiteral("0b6f6b8c-3f1d-4d4f-a2d5-7a8f2b9c1e33") },
        { QStringLiteral("name"), QStringLiteral("Team Fortress 2 Classified") },
        { QStringLiteral("sourceName"), QStringLiteral("Steam") },
        { QStringLiteral("platformNames"), QJsonArray{ QStringLiteral("PC (Windows)") } },
        { QStringLiteral("installDirectory"),
          QStringLiteral("D:\\SteamLibrary\\steamapps\\common\\Team Fortress 2 Classified\\") },
        { QStringLiteral("occurredAtUtc"), dotNet(starting) }
    };
    QString error;
    QVERIFY2(context.upsert(source, message, QStringLiteral("starting"), error), qPrintable(error));
    message[QStringLiteral("occurredAtUtc")] = dotNet(starting.addSecs(35));
    QVERIFY2(context.upsert(source, message, QStringLiteral("started"), error), qPrintable(error));

    // QueryFullProcessImageName spelling, which need not match Playnite's case.
    const QString game = QStringLiteral(
        "D:\\SteamLibrary\\SteamApps\\common\\Team Fortress 2 Classified\\tf2classified_win64.exe");
    const ProcessWorld world = startedByStore(4242, QStringLiteral("D:/SteamLibrary/steam.exe"));
    const auto match = [&](const QDateTime& started) {
        return context.matchForeground(4242, game, false, {}, started, world.lookup(), world.list());
    };
    const integration::ExternalGameMatch launched = match(starting.addSecs(25));
    QCOMPARE(launched.confidence, integration::MatchConfidence::LaunchedInstallDirectory);
    QVERIFY(launched.authorizesWindowedCapture());
    QCOMPARE(launched.session.name, QStringLiteral("Team Fortress 2 Classified"));
    QVERIFY(!match(starting.addSecs(-30)).authorizesWindowedCapture());
    QVERIFY(!context.matchForeground(4242, QStringLiteral("D:\\SteamLibrary\\steam.exe"), false, {},
                                     starting.addSecs(25), world.lookup(), world.list())
                 .authorizesWindowedCapture());

    // The plugin's reconnect snapshot carries neither phase nor time.
    QJsonObject snapshot = message;
    snapshot.remove(QStringLiteral("occurredAtUtc"));
    QVERIFY2(context.replaceSource(source, QJsonArray{snapshot}, error), qPrintable(error));
    QVERIFY(match(starting.addSecs(25)).authorizesWindowedCapture());

    // GameHQ started after the launch: the snapshot is all it knows, and
    // without launch timing nothing proves which program is the game.
    integration::ExternalGameContext late;
    QVERIFY2(late.replaceSource(source, QJsonArray{snapshot}, error), qPrintable(error));
    QVERIFY(!late.matchForeground(4242, game, false, {}, starting.addSecs(25), world.lookup(),
                                  world.list()).authorizesWindowedCapture());

    // Stopping the game withdraws the identity at once.
    QVERIFY(context.remove(source, message.value(QStringLiteral("sessionId")).toString()));
    QVERIFY(!match(starting.addSecs(25)).authorizesWindowedCapture());
}

void IntegrationServiceTest::xboxShellFallbackStaysNarrow()
{
    // Only Xbox mode surfaces may hand the capture gate to a Playnite game.
    QVERIFY(integration::isXboxShellSurface(QStringLiteral("XboxPcApp.exe"), {}));
    QVERIFY(integration::isXboxShellSurface(QStringLiteral("GameBar.exe"), {}));
    QVERIFY(integration::isXboxShellSurface(QStringLiteral("ApplicationFrameHost.exe"),
                                            QStringLiteral("XBOX")));
    QVERIFY(!integration::isXboxShellSurface(QStringLiteral("ApplicationFrameHost.exe"),
                                             QStringLiteral("Calculator")));
    QVERIFY(!integration::isXboxShellSurface(QStringLiteral("explorer.exe"), {}));
    QVERIFY(!integration::isXboxShellSurface(QStringLiteral("brave.exe"),
                                             QStringLiteral("Xbox")));

    // Only started sessions with a launched process id can be verified.
    integration::ExternalGameContext context;
    QString error;
    QVERIFY(context.upsert(QStringLiteral("GameHQ.Playnite"), {
        { QStringLiteral("sessionId"), QStringLiteral("launched") },
        { QStringLiteral("startedProcessId"), 55 }
    }, QStringLiteral("started"), error));
    QVERIFY(context.upsert(QStringLiteral("GameHQ.Playnite"), {
        { QStringLiteral("sessionId"), QStringLiteral("no-pid") }
    }, QStringLiteral("started"), error));
    QVERIFY(context.upsert(QStringLiteral("GameHQ.Playnite"), {
        { QStringLiteral("sessionId"), QStringLiteral("starting") },
        { QStringLiteral("startedProcessId"), 77 }
    }, QStringLiteral("starting"), error));
    const QList<integration::ExternalGameSession> launched = context.launchedSessions();
    QCOMPARE(launched.size(), 1);
    QCOMPARE(launched.first().sessionId, QStringLiteral("launched"));
}

void IntegrationServiceTest::overlappingPlayniteReconnectKeepsLiveState()
{
    // Playnite reconnects before its old socket reports the disconnect. The
    // stale disconnect must not expire the replacement's state.
    IntegrationService service(QStringLiteral("9.8.7"), nullptr, 50);
    QString error;
    const QString name = testServerName();
    QVERIFY2(service.start(error, name), qPrintable(error));

    QLocalSocket oldClient;
    oldClient.connectToServer(name);
    QVERIFY(oldClient.waitForConnected(1000));
    sendObject(oldClient, hello(1, 1, QStringLiteral("GameHQ.Playnite")));
    QJsonObject reply;
    QTRY_VERIFY_WITH_TIMEOUT(oldClient.bytesAvailable() >= 4, 1000);
    QVERIFY(takeObject(oldClient, reply));

    // The replacement connects and publishes its session while the old socket
    // is still open.
    QLocalSocket newClient;
    newClient.connectToServer(name);
    QVERIFY(newClient.waitForConnected(1000));
    sendObject(newClient, hello(1, 1, QStringLiteral("GameHQ.Playnite")));
    QTRY_VERIFY_WITH_TIMEOUT(newClient.bytesAvailable() >= 4, 1000);
    QVERIFY(takeObject(newClient, reply));
    sendObject(newClient, {
        { QStringLiteral("type"), QStringLiteral("playnite.game.started") },
        { QStringLiteral("sessionId"), QStringLiteral("session-new") },
        { QStringLiteral("name"), QStringLiteral("Live Title") },
        { QStringLiteral("startedProcessId"), 4321 }
    });
    QTRY_COMPARE_WITH_TIMEOUT(service.externalContext()->sessionCount(), 1, 1000);

    // Only now does the superseded socket drop.
    oldClient.abort();
    QTest::qWait(200); // well past the 50 ms grace used by this fixture
    QCOMPARE(service.externalContext()->sessionCount(), 1);

    // When the last Playnite client leaves, the state does expire.
    newClient.abort();
    QTRY_COMPARE_WITH_TIMEOUT(service.externalContext()->sessionCount(), 0, 1000);
}

void IntegrationServiceTest::handlerDisconnectDuringBufferedFramesIsSafe()
{
    // Two frames arrive in one read and the first one makes the service drop
    // the client. Dispatching the second must not touch the erased entry.
    IntegrationService service(QStringLiteral("9.8.7"), nullptr, 50);
    QString error;
    const QString name = testServerName();
    QVERIFY2(service.start(error, name), qPrintable(error));
    QLocalSocket client;
    client.connectToServer(name);
    QVERIFY(client.waitForConnected(1000));
    sendObject(client, hello(1, 1, QStringLiteral("GameHQ.Playnite")));
    QJsonObject reply;
    QTRY_VERIFY_WITH_TIMEOUT(client.bytesAvailable() >= 4, 1000);
    QVERIFY(takeObject(client, reply));

    // A malformed lifecycle message is a fatal protocol error: the handler
    // disconnects the client while readClient still has a frame to deliver.
    QString encodeError;
    const QByteArray fatal = integration::encodeFrame({
        { QStringLiteral("type"), QStringLiteral("playnite.game.started") },
        { QStringLiteral("sessionId"), QJsonValue() }
    }, encodeError);
    QVERIFY(!fatal.isEmpty());
    const QByteArray trailing = integration::encodeFrame({
        { QStringLiteral("type"), QStringLiteral("status.request") },
        { QStringLiteral("requestId"), QStringLiteral("after-disconnect") }
    }, encodeError);
    QVERIFY(!trailing.isEmpty());

    const QByteArray both = fatal + trailing;
    QCOMPARE(client.write(both), both.size());
    client.flush();

    // The service must survive and the session state must stay empty.
    QTest::qWait(200);
    QCOMPARE(service.externalContext()->sessionCount(), 0);

    // The server is still healthy for a brand new client.
    QLocalSocket fresh;
    fresh.connectToServer(name);
    QVERIFY(fresh.waitForConnected(1000));
    sendObject(fresh, hello(1, 1, QStringLiteral("GameHQ.Test")));
    QTRY_VERIFY_WITH_TIMEOUT(fresh.bytesAvailable() >= 4, 1000);
    QVERIFY(takeObject(fresh, reply));
    QCOMPARE(reply.value(QStringLiteral("type")).toString(), QStringLiteral("hello.ack"));
}

void IntegrationServiceTest::sessionsPerSourceAreCappedOldestFirst()
{
    const QString playnite = QStringLiteral("GameHQ.Playnite");
    const int cap = integration::ExternalGameContext::MaxSessionsPerSource;
    integration::ExternalGameContext context;
    QString error;
    auto game = [](int index) {
        return QJsonObject{ { QStringLiteral("sessionId"), QStringLiteral("s%1").arg(index) } };
    };
    QVERIFY2(context.upsert(QStringLiteral("Other"), game(0), QStringLiteral("started"), error),
             qPrintable(error));
    for (int i = 0; i < cap; ++i)
        QVERIFY2(context.upsert(playnite, game(i), QStringLiteral("starting"), error),
                 qPrintable(error));
    QCOMPARE(context.sessionCount(), cap + 1);

    // Updating a held session refreshes it instead of growing the source,
    // and leaves s1 as its oldest.
    QVERIFY(context.upsert(playnite, game(0), QStringLiteral("started"), error));
    QCOMPARE(context.sessionCount(), cap + 1);

    auto heldSessions = [&context, &playnite] {
        QSet<QString> held;
        for (const integration::ExternalGameSession &session : context.sessions()) {
            if (session.sourceId == playnite)
                held.insert(session.sessionId);
        }
        return held;
    };
    QVERIFY(context.upsert(playnite, game(cap), QStringLiteral("starting"), error));
    QCOMPARE(context.sessionCount(), cap + 1);
    QSet<QString> held = heldSessions();
    QVERIFY(held.contains(QStringLiteral("s0")));
    QVERIFY(!held.contains(QStringLiteral("s1")));

    // A flood of new sessions never grows past the cap.
    for (int i = cap + 1; i < cap * 4; ++i)
        QVERIFY(context.upsert(playnite, game(i), QStringLiteral("starting"), error));
    QCOMPARE(context.sessionCount(), cap + 1);
    held = heldSessions();
    QCOMPARE(held.size(), cap);
    QVERIFY(!held.contains(QStringLiteral("s0")));
    QVERIFY(!held.contains(QStringLiteral("s1")));
    QVERIFY(held.contains(QStringLiteral("s%1").arg(cap * 3)));
    QVERIFY(held.contains(QStringLiteral("s%1").arg(cap * 4 - 1)));
    // Another source's entry is never evicted by Playnite's flood.
    QCOMPARE(context.sessionCount() - held.size(), 1);
}

// aud3-f12: Playnite 0.4.14 and older overwrote a game's session on a new
// launch without reporting the old one stopped. A new session of the same
// game from the same source must end the earlier one, so no ghost stays.
void IntegrationServiceTest::relaunchingAGameEndsItsEarlierSession()
{
    const QString playnite = QStringLiteral("GameHQ.Playnite");
    integration::ExternalGameContext context;
    QString error;
    auto launch = [](const QString &session, const QString &game, quint32 pid) {
        QJsonObject object{ { QStringLiteral("sessionId"), session },
                            { QStringLiteral("playniteGameId"), game },
                            { QStringLiteral("name"), QStringLiteral("Example") } };
        if (pid)
            object[QStringLiteral("startedProcessId")] = int(pid);
        return object;
    };
    auto ids = [&context] {
        QStringList held;
        for (const integration::ExternalGameSession &session : context.sessions())
            held << session.sourceId + QLatin1Char('/') + session.sessionId;
        held.sort();
        return held;
    };
    QVERIFY2(context.upsert(playnite, launch(QStringLiteral("old"), QStringLiteral("game-a"), 0),
                            QStringLiteral("starting"), error), qPrintable(error));
    QVERIFY(context.upsert(playnite, launch(QStringLiteral("old"), QStringLiteral("game-a"), 55),
                           QStringLiteral("started"), error));
    QVERIFY(context.upsert(playnite, launch(QStringLiteral("other"), QStringLiteral("game-b"), 66),
                           QStringLiteral("started"), error));
    QVERIFY(context.upsert(QStringLiteral("Other"), launch(QStringLiteral("x"), QStringLiteral("game-a"), 77),
                           QStringLiteral("started"), error));
    // A session without a game id never supersedes anything.
    QVERIFY(context.upsert(playnite, QJsonObject{ { QStringLiteral("sessionId"), QStringLiteral("anon") } },
                           QStringLiteral("started"), error));
    QCOMPARE(context.sessionCount(), 4);

    const quint64 before = context.stateVersion();
    QVERIFY(context.upsert(playnite, launch(QStringLiteral("new"), QStringLiteral("game-a"), 0),
                           QStringLiteral("starting"), error));
    QVERIFY(context.stateVersion() != before);
    QCOMPARE(ids(), (QStringList{ QStringLiteral("GameHQ.Playnite/anon"), QStringLiteral("GameHQ.Playnite/new"),
                                  QStringLiteral("GameHQ.Playnite/other"), QStringLiteral("Other/x") }));
    // The old launch's process no longer vouches for anything.
    QCOMPARE(context.matchForeground(55, QStringLiteral("C:/Games/x.exe"), false, {}).confidence,
             integration::MatchConfidence::None);
    // A late "stopped" for the superseded session is harmless; updating the
    // new session keeps it.
    QVERIFY(!context.remove(playnite, QStringLiteral("old")));
    QVERIFY(context.upsert(playnite, launch(QStringLiteral("new"), QStringLiteral("game-a"), 88),
                           QStringLiteral("started"), error));
    QCOMPARE(context.sessionCount(), 4);
    QCOMPARE(context.matchForeground(88, QStringLiteral("C:/Games/x.exe"), false, {}).confidence,
             integration::MatchConfidence::ExactProcess);

    // The fixed plugin reports the old session stopped before the new start.
    QVERIFY(context.remove(playnite, QStringLiteral("new")));
    QVERIFY(context.upsert(playnite, launch(QStringLiteral("third"), QStringLiteral("game-a"), 0),
                           QStringLiteral("starting"), error));
    QCOMPARE(context.sessionCount(), 4);
}

void IntegrationServiceTest::pipeClientsAreIdentifiedByProcessPath()
{
    QLocalServer server;
    const QString name = testServerName() + QStringLiteral(".peer");
    QVERIFY(server.listen(name));
    QLocalSocket client;
    client.connectToServer(name);
    QVERIFY(client.waitForConnected(1000));
    QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 1000);
    QLocalSocket *accepted = server.nextPendingConnection();
    QVERIFY(accepted);
    const integration::LocalPeer peer = integration::identifyLocalPeer(accepted);
    QCOMPARE(peer.processId, quint32(QCoreApplication::applicationPid()));
    QCOMPARE(peer.executablePath.toLower(), QCoreApplication::applicationFilePath().toLower());
    QVERIFY(integration::describeLocalPeer(peer).contains(peer.executablePath));
    QVERIFY(integration::identifyLocalPeer(nullptr).executablePath.isEmpty());

    QVERIFY(IntegrationService::isExpectedPlayniteHost(
        QStringLiteral("Apps/Playnite/Playnite.DesktopApp.exe")));
    QVERIFY(IntegrationService::isExpectedPlayniteHost(
        QStringLiteral("Apps/Playnite/playnite.fullscreenapp.EXE")));
    QVERIFY(!IntegrationService::isExpectedPlayniteHost(QString()));
    QVERIFY(!IntegrationService::isExpectedPlayniteHost(QStringLiteral("Tools/NotPlaynite.exe")));
    QVERIFY(!IntegrationService::isExpectedPlayniteHost(
        QStringLiteral("Apps/Playnite.Data/helper.exe")));

    // A client claiming the Playnite name from another program is tagged in
    // the log with its real executable, but not refused.
    IntegrationService service(QStringLiteral("1.0"));
    QString error;
    const QString serviceName = testServerName();
    QVERIFY2(service.start(error, serviceName), qPrintable(error));
    QLocalSocket impostor;
    impostor.connectToServer(serviceName);
    QVERIFY(impostor.waitForConnected(1000));
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
        QStringLiteral("claims to be Playnite but runs as .*%1")
            .arg(QRegularExpression::escape(
                QFileInfo(QCoreApplication::applicationFilePath()).fileName())),
        QRegularExpression::CaseInsensitiveOption));
    sendObject(impostor, hello(1, 1, QStringLiteral("GameHQ.Playnite")));
    QJsonObject reply;
    QTRY_VERIFY_WITH_TIMEOUT(impostor.bytesAvailable() >= 4, 1000);
    QVERIFY(takeObject(impostor, reply));
    QCOMPARE(reply.value(QStringLiteral("type")).toString(), QStringLiteral("hello.ack"));
}

// #43 (TF2 Classified): the four ways a Playnite Steam launch can miss the
// game's window. Only a real process relationship authorises it; every case is
// explained in the log so a reporter's log names the rule that failed.
void IntegrationServiceTest::steamLaunchCasesStayStrictAndAreExplained()
{
    integration::ExternalGameContext context;
    const QString source = QStringLiteral("GameHQ.Playnite");
    const QString folder = QStringLiteral("E:/Games/Steam/steamapps/common/Team Fortress 2 Classified");
    const QString game = folder + QStringLiteral("/tf2classified_win64.exe");
    const quint32 gamePid = 31528;
    const quint32 launcherPid = 900;
    const QDateTime starting = QDateTime(QDate(2026, 11, 28), QTime(10, 59, 46), QTimeZone::UTC);
    const QDateTime gameStarted = starting.addSecs(3);
    bool launcherIsParent = false;
    const auto isDescendant = [&](quint32 child, quint32 ancestor) {
        return launcherIsParent && child == gamePid && ancestor == launcherPid;
    };
    const auto match = [&] {
        return context.matchForeground(gamePid, game, false, isDescendant, gameStarted);
    };
    const auto explain = [&] {
        return context.explainForeground(gamePid, game, isDescendant, gameStarted);
    };
    QCOMPARE(explain(), QStringLiteral("no Playnite game is running"));

    QJsonObject session{
        { QStringLiteral("sessionId"), QStringLiteral("tf2c-launch") },
        { QStringLiteral("name"), QStringLiteral("Team Fortress 2 Classified") },
        { QStringLiteral("installDirectory"), folder },
        { QStringLiteral("occurredAtUtc"), starting.toString(Qt::ISODate) }
    };
    QString error;

    // 1. Missing started event: the launch never reached "started".
    QVERIFY(context.upsert(source, session, QStringLiteral("starting"), error));
    QCOMPARE(match().confidence, integration::MatchConfidence::None);
    QVERIFY2(explain().contains(QStringLiteral("\"Team Fortress 2 Classified\" starting: pid none")),
             qPrintable(explain()));
    QVERIFY2(explain().contains(QStringLiteral("process start 3.0 s after the launch")),
             qPrintable(explain()));

    // 2. Incorrect launcher pid: Playnite's folder watcher reported a process
    // that is neither the game nor its ancestor. The folder rule needs an
    // unknown pid, so the window stays unauthorised.
    session[QStringLiteral("startedProcessId")] = int(launcherPid);
    session[QStringLiteral("occurredAtUtc")] = starting.addSecs(2).toString(Qt::ISODate);
    QVERIFY(context.upsert(source, session, QStringLiteral("started"), error));
    QCOMPARE(match().confidence, integration::MatchConfidence::None);
    QVERIFY(!match().authorizesWindowedCapture());
    QVERIFY2(explain().contains(QStringLiteral("pid 900 (another process)")), qPrintable(explain()));
    QVERIFY2(explain().contains(QStringLiteral("install folder inside")), qPrintable(explain()));

    // 3. Genuine descendant: the reported launcher started the game.
    launcherIsParent = true;
    QCOMPARE(match().confidence, integration::MatchConfidence::DescendantProcess);
    QVERIFY(match().authorizesWindowedCapture());
    QVERIFY2(explain().contains(QStringLiteral("pid 900 (an ancestor)")), qPrintable(explain()));
    launcherIsParent = false;

    // 4. Mismatched install directory: a mod entry makes Playnite watch the
    // base game's folder. "Team Fortress 2" is a name prefix of the real folder
    // but not a parent of it, so nothing matches, with or without a pid.
    session[QStringLiteral("installDirectory")] =
        QStringLiteral("E:/Games/Steam/steamapps/common/Team Fortress 2");
    QVERIFY(context.upsert(source, session, QStringLiteral("started"), error));
    QCOMPARE(match().confidence, integration::MatchConfidence::None);
    QVERIFY2(explain().contains(QStringLiteral("install folder outside")), qPrintable(explain()));
    session.remove(QStringLiteral("startedProcessId"));
    QVERIFY(context.upsert(source, session, QStringLiteral("started"), error));
    QCOMPARE(match().confidence, integration::MatchConfidence::None);
    QCOMPARE(context.matchForeground(gamePid, game, true, isDescendant, gameStarted).confidence,
             integration::MatchConfidence::None);

    // The exact game pid still authorises, whatever the folder says.
    session[QStringLiteral("startedProcessId")] = int(gamePid);
    QVERIFY(context.upsert(source, session, QStringLiteral("started"), error));
    QCOMPARE(match().confidence, integration::MatchConfidence::ExactProcess);
    QVERIFY2(explain().contains(QStringLiteral("pid 31528 (this process)")), qPrintable(explain()));
}

namespace
{
QStringList g_capturedInfo;
QtMessageHandler g_previousHandler = nullptr;
void captureInfo(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (type == QtInfoMsg && message.startsWith(QStringLiteral("Playnite session")))
        g_capturedInfo << message;
    else if (g_previousHandler)
        g_previousHandler(type, context, message);
}
}

void IntegrationServiceTest::lifecycleLogLinesAreSafeAndBounded()
{
    integration::ExternalGameContext context;
    const QString source = QStringLiteral("GameHQ.Playnite");
    g_capturedInfo.clear();
    g_previousHandler = qInstallMessageHandler(captureInfo);
    QString error;
    QJsonObject session{
        { QStringLiteral("sessionId"), QStringLiteral("forged\nline-session") },
        { QStringLiteral("name"), QStringLiteral("Game\nGameDetector: fake line") },
        { QStringLiteral("installDirectory"), QStringLiteral("D:\\Steam\\steamapps\\common\\Game\\") },
        { QStringLiteral("launchExecutable"), QStringLiteral("D:/Steam/steamapps/common/Game/game.exe") },
        { QStringLiteral("startedProcessId"), 4242 }
    };
    QVERIFY(context.upsert(source, session, QStringLiteral("started"), error));
    QVERIFY(context.remove(source, QStringLiteral("forged\nline-session")));
    for (int i = 0; i < 100; ++i) {
        session[QStringLiteral("sessionId")] = QStringLiteral("spam-%1").arg(i);
        QVERIFY(context.upsert(source, session, QStringLiteral("started"), error));
    }
    qInstallMessageHandler(g_previousHandler);

    QVERIFY(g_capturedInfo.size() >= 2);
    const QString first = g_capturedInfo.first();
    QVERIFY2(first.startsWith(QStringLiteral("Playnite session started: game=\"Game?GameDetector: fake line\"")),
             qPrintable(first));
    QVERIFY2(first.contains(QStringLiteral("pid=4242 launchExe=\"game.exe\"")), qPrintable(first));
    QVERIFY2(first.contains(QStringLiteral("installDir=\"D:/Steam/steamapps/common/Game\"")),
             qPrintable(first));
    QVERIFY2(first.contains(QStringLiteral("session=\"forged?l\"")), qPrintable(first));
    QVERIFY2(g_capturedInfo.at(1).startsWith(QStringLiteral("Playnite session stopped: game=")),
             qPrintable(g_capturedInfo.at(1)));
    for (const QString &line : std::as_const(g_capturedInfo))
        QVERIFY(!line.contains(QLatin1Char('\n')));
    QCOMPARE(g_capturedInfo.size(), int(integration::ExternalGameContext::MaxLifecycleLogLines));
}

namespace
{
const QString kTf2cSource = QStringLiteral("GameHQ.Playnite");
const QString kTf2cFolder = QStringLiteral("E:/Games/Steam/steamapps/common/Team Fortress 2 Classified");
const QString kTf2cGame = kTf2cFolder + QStringLiteral("/tf2classified_win64.exe");
const QString kTf2cHelper = kTf2cFolder + QStringLiteral("/bin/crashhandler.exe");
const QString kTf2cLauncher = kTf2cFolder + QStringLiteral("/tf2classified.exe");
const QString kSteam = QStringLiteral("E:/Games/Steam/steam.exe");
constexpr quint32 kSteamPid = 9000, kGamePid = 33032, kStubPid = 30452, kHelperPid = 41000;
const QDateTime kConnected = QDateTime(QDate(2026, 11, 28), QTime(19, 10, 44, 555), QTimeZone::UTC);
const QDateTime kGameStarted = QDateTime(QDate(2026, 11, 28), QTime(19, 10, 28, 262), QTimeZone::UTC);

QJsonObject tf2cSnapshot(quint32 reportedPid)
{
    QJsonObject snapshot{
        { QStringLiteral("sessionId"), QStringLiteral("bb9eddb2-0000-4000-8000-000000000000") },
        { QStringLiteral("playniteGameId"), QStringLiteral("tf2c-game") },
        { QStringLiteral("name"), QStringLiteral("Team Fortress 2 Classified") },
        { QStringLiteral("sourceName"), QStringLiteral("Steam") },
        { QStringLiteral("installDirectory"), kTf2cFolder }
    };
    if (reportedPid)
        snapshot[QStringLiteral("startedProcessId")] = int(reportedPid);
    return snapshot;
}

// Steam has run for an hour; the game it restarted runs from its folder.
void runTf2cAsLogged(ProcessWorld &world)
{
    world.run(kSteamPid, kSteam, kGameStarted.addSecs(-3600), 4);
    world.run(kGamePid, kTf2cGame, kGameStarted, kSteamPid);
}
} // namespace

// #43 Beta 8 log: Playnite's plugin connected after TF2 Classified had started,
// so the session arrived only in a reconnect snapshot (no event times), naming
// pid 30452, a process that was neither the game nor its ancestor: a launch
// stub that restarted the game through Steam and exited. The game's folder,
// its start shortly before the snapshot, and Steam having started it as the
// only such program from the folder identify it; nothing else does.
void IntegrationServiceTest::snapshotOnlySteamRestartMatchesTheGame()
{
    const auto noParent = [](quint32, quint32) { return false; };
    ProcessWorld world;
    runTf2cAsLogged(world);
    QDateTime now = kConnected;
    integration::ExternalGameContext context;
    context.setClockForTesting([&] { return now; });
    QString error;
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{tf2cSnapshot(kStubPid)}, error),
             qPrintable(error));
    now = kConnected.addSecs(1); // the first screenshot after the snapshot
    const auto match = [&](const QString &path, const QDateTime &started) {
        return context.matchForeground(kGamePid, path, false, noParent, started, world.lookup(),
                                       world.list());
    };
    const auto explain = [&] {
        return context.explainForeground(kGamePid, kTf2cGame, noParent, kGameStarted, world.lookup());
    };

    const auto handedOff = match(kTf2cGame, kGameStarted);
    QCOMPARE(handedOff.confidence, integration::MatchConfidence::LaunchedInstallDirectory);
    QVERIFY(handedOff.authorizesWindowedCapture());
    QCOMPARE(handedOff.session.name, QStringLiteral("Team Fortress 2 Classified"));
    QVERIFY2(explain().contains(QStringLiteral("pid 30452 (another process, exited)")), qPrintable(explain()));
    QVERIFY2(explain().contains(QStringLiteral("process start 16.3 s before the snapshot")),
             qPrintable(explain()));

    // Without process information nothing is authorized.
    QCOMPARE(context.matchForeground(kGamePid, kTf2cGame, false, noParent, kGameStarted).confidence,
             integration::MatchConfidence::None);
    QCOMPARE(context.matchForeground(kGamePid, kTf2cGame, false, noParent, kGameStarted, world.lookup())
                 .confidence,
             integration::MatchConfidence::None);

    // A program from another folder, or one started long before or after the
    // snapshot, is not this launch.
    QVERIFY(!match(kSteam, kGameStarted).authorizesWindowedCapture());
    QVERIFY(!match(kTf2cGame, kConnected.addSecs(-11 * 60)).authorizesWindowedCapture());
    QVERIFY(!match(kTf2cGame, kConnected.addSecs(60)).authorizesWindowedCapture());

    // The reported pid now belongs to an unrelated running program: it contradicts the folder.
    world.run(kStubPid, QStringLiteral("C:/Windows/System32/notepad.exe"), kGameStarted.addSecs(-2),
              kSteamPid);
    QCOMPARE(match(kTf2cGame, kGameStarted).confidence, integration::MatchConfidence::None);
    QVERIFY2(explain().contains(QStringLiteral("running outside the install folder")), qPrintable(explain()));
    // A running process GameHQ cannot inspect does not vouch for the folder.
    world.facts[kStubPid].executablePath.clear();
    QCOMPARE(match(kTf2cGame, kGameStarted).confidence, integration::MatchConfidence::None);

    // A launcher still open in the game's folder dates the launch itself.
    world.facts[kStubPid].executablePath = kTf2cLauncher;
    QCOMPARE(match(kTf2cGame, kGameStarted).confidence, integration::MatchConfidence::LaunchedInstallDirectory);
    QVERIFY2(explain().contains(QStringLiteral("2.0 s after the reported process")), qPrintable(explain()));
    QVERIFY(!match(kTf2cGame, kGameStarted.addSecs(-32)).authorizesWindowedCapture());
    world.exit(kStubPid);

    // A second session holding the same folder makes it ambiguous.
    QJsonObject second = tf2cSnapshot(0);
    second[QStringLiteral("sessionId")] = QStringLiteral("second-session");
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{tf2cSnapshot(kStubPid), second}, error),
             qPrintable(error));
    QCOMPARE(match(kTf2cGame, kGameStarted).confidence, integration::MatchConfidence::None);

    // A later snapshot keeps the time GameHQ first saw the launch.
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{tf2cSnapshot(kStubPid)}, error),
             qPrintable(error));
    now = kConnected.addSecs(30 * 60);
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{tf2cSnapshot(kStubPid)}, error),
             qPrintable(error));
    QCOMPARE(match(kTf2cGame, kGameStarted).confidence, integration::MatchConfidence::LaunchedInstallDirectory);
    QCOMPARE(context.sessions().constFirst().firstSeenAtUtc, kConnected);
}

void IntegrationServiceTest::reusedLauncherPidCannotAuthorizeCapture()
{
    integration::ExternalGameContext context;
    QDateTime now = kConnected;
    context.setClockForTesting([&] { return now; });
    const QJsonArray snapshot{tf2cSnapshot(kStubPid)};
    QString error;
    QVERIFY(context.replaceSource(kTf2cSource, snapshot, error));

    ProcessWorld world;
    world.run(kSteamPid, kSteam, kGameStarted.addSecs(-3600), 4);
    world.run(kStubPid, QStringLiteral("C:/Launcher/start.exe"), kGameStarted.addSecs(-2), kSteamPid);
    // The launcher can start the game after Playnite has reported its PID.
    now = kConnected.addMSecs(500);
    world.run(kGamePid, kTf2cGame, now, kStubPid);
    const auto match = [&](quint32 pid) { return world.match(context, pid); };
    const auto shellCandidate = [&](quint32 pid) {
        const auto launched = context.launchedSessions();
        return !launched.isEmpty()
            && integration::matchesLaunchedProcess(launched.constFirst(), pid, world.descendants(),
                                                   world.facts.value(pid).startedUtc, world.lookup());
    };
    QCOMPARE(match(kStubPid).confidence, integration::MatchConfidence::ExactProcess);
    QCOMPARE(match(kGamePid).confidence, integration::MatchConfidence::DescendantProcess);
    QVERIFY(shellCandidate(kStubPid));
    QVERIFY(shellCandidate(kGamePid));

    // Playnite already reported this PID before its new owner even existed.
    world.exit(kStubPid);
    world.run(kStubPid, QStringLiteral("C:/Windows/System32/notepad.exe"), kConnected.addSecs(1), 4);
    world.run(kHelperPid, QStringLiteral("C:/Tools/child.exe"), kConnected.addSecs(2), kStubPid);
    now = kConnected.addSecs(3);
    // The first window check may come after a reconnect with no event times.
    QVERIFY(context.replaceSource(kTf2cSource, snapshot, error));
    QVERIFY(!shellCandidate(kHelperPid));
    QVERIFY(!match(kStubPid).authorizesWindowedCapture());
    QVERIFY(!match(kHelperPid).authorizesWindowedCapture());
    QVERIFY(!shellCandidate(kStubPid));

    // The child keeps the numeric parent link after the replacement exits.
    world.exit(kStubPid);
    now = kConnected.addSecs(3600);
    QVERIFY(context.replaceSource(kTf2cSource, snapshot, error));
    QVERIFY(!match(kHelperPid).authorizesWindowedCapture());
    QVERIFY(!shellCandidate(kHelperPid));

    // A replacement in the game folder cannot date a fresh folder match
    // for itself or a second executable from the folder.
    world.exit(kGamePid);
    world.run(kStubPid, kTf2cLauncher, kConnected.addSecs(4), kSteamPid);
    QVERIFY(!match(kStubPid).authorizesWindowedCapture());
    world.run(kGamePid, kTf2cGame, kConnected.addSecs(5), kSteamPid);
    QVERIFY(!match(kGamePid).authorizesWindowedCapture());
    QCOMPARE(world.listings, 0);
}

void IntegrationServiceTest::processIdentityRequiresAStartedSession()
{
    integration::ExternalGameContext context;
    QDateTime now = kGameStarted.addSecs(-60);
    context.setClockForTesting([&] { return now; });
    auto session = tf2cSnapshot(kStubPid);
    session[QStringLiteral("occurredAtUtc")] = now.toString(Qt::ISODateWithMs);
    QString error;
    QVERIFY(context.upsert(kTf2cSource, session, QStringLiteral("starting"), error));
    ProcessWorld world;
    world.run(kStubPid, kTf2cLauncher, kGameStarted.addSecs(-2), kSteamPid);
    world.run(kGamePid, kTf2cGame, kGameStarted, kStubPid);
    const auto match = [&](quint32 pid) { return world.match(context, pid); };
    QVERIFY(!match(kStubPid).authorizesWindowedCapture());
    QVERIFY(!match(kGamePid).authorizesWindowedCapture());

    // The launcher appeared after "starting", but before the PID was confirmed.
    now = kConnected;
    session[QStringLiteral("occurredAtUtc")] = kGameStarted.addSecs(1).toString(Qt::ISODateWithMs);
    QVERIFY(context.upsert(kTf2cSource, session, QStringLiteral("started"), error));
    QCOMPARE(match(kStubPid).confidence, integration::MatchConfidence::ExactProcess);
    QCOMPARE(match(kGamePid).confidence, integration::MatchConfidence::DescendantProcess);
    // A single PID lookup can supply a missing window start time.
    QCOMPARE(context.matchForeground(kStubPid, {}, false, {}, {}, world.lookup()).confidence,
             integration::MatchConfidence::ExactProcess);
    // Windows' numeric parent link alone cannot explain a child older than its parent.
    world.facts[kGamePid].startedUtc = kGameStarted.addSecs(-3);
    QVERIFY(!match(kGamePid).authorizesWindowedCapture());
    world.facts[kGamePid].startedUtc = kGameStarted;
    world.facts[kStubPid].startedUtc = {};
    QVERIFY(!match(kStubPid).authorizesWindowedCapture());
    QVERIFY(!match(kGamePid).authorizesWindowedCapture());
    world.exit(kStubPid);
    QCOMPARE(match(kGamePid).confidence, integration::MatchConfidence::DescendantProcess);

    // The delayed started event predates the new owner, even though receipt does not.
    world.run(kStubPid, kTf2cLauncher, kGameStarted.addSecs(10), kSteamPid);
    QVERIFY(!match(kStubPid).authorizesWindowedCapture());

    context.scheduleSourceExpiry(kTf2cSource, 0);
    QTRY_COMPARE_WITH_TIMEOUT(context.sessionCount(), 0, 1000);
    QVERIFY(!match(kGamePid).authorizesWindowedCapture());
    QVERIFY(context.launchedSessions().isEmpty());
    // A new launch can legitimately report the same PID.
    session[QStringLiteral("sessionId")] = QStringLiteral("new-launch");
    session[QStringLiteral("occurredAtUtc")] = now.toString(Qt::ISODateWithMs);
    QVERIFY(context.upsert(kTf2cSource, session, QStringLiteral("started"), error));
    QCOMPARE(match(kStubPid).confidence, integration::MatchConfidence::ExactProcess);
}

// Reviewer, Beta 9: a helper from the game's folder passes the folder and the
// timing checks. Whether it becomes capturable in Only in games is exactly
// whether its match authorizes windowed capture; it must not, whether it
// starts before the game or after it.
void IntegrationServiceTest::helperFromTheGamesFolderIsNeverAuthorized()
{
    ProcessWorld world;
    world.run(kSteamPid, kSteam, kGameStarted.addSecs(-3600), 4);
    integration::ExternalGameContext context;
    context.setClockForTesting([] { return kConnected; });
    QString error;
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{tf2cSnapshot(kStubPid)}, error),
             qPrintable(error));
    const auto descends = world.descendants();
    const auto authorizes = [&](quint32 pid, const QString &path) {
        const integration::ReportedProcess facts = world.facts.value(pid);
        return context.matchForeground(pid, path, false, descends, facts.startedUtc, world.lookup(),
                                       world.list()).authorizesWindowedCapture();
    };

    // Helper first: a launcher in the game's folder, started by Steam, starts
    // a helper and then the game. Neither child is the launch's own program;
    // without more evidence the game is refused too, and only the launcher
    // Steam started counts. Playnite's reported stub has exited, as logged.
    constexpr quint32 kLauncherPid = 30500;
    world.run(kLauncherPid, kTf2cLauncher, kGameStarted.addSecs(-10), kSteamPid);
    world.run(kHelperPid, kTf2cHelper, kGameStarted.addSecs(-5), kLauncherPid);
    QVERIFY(!authorizes(kHelperPid, kTf2cHelper));
    world.run(kGamePid, kTf2cGame, kGameStarted, kLauncherPid);
    QVERIFY(!authorizes(kHelperPid, kTf2cHelper));
    QVERIFY(!authorizes(kGamePid, kTf2cGame));
    QVERIFY(authorizes(kLauncherPid, kTf2cLauncher));
    for (quint32 pid : { kHelperPid, kGamePid, kLauncherPid })
        world.exit(pid);

    // Steam starts the game itself; a helper the game starts is not the game,
    // and does not make the game ambiguous.
    world.run(kGamePid, kTf2cGame, kGameStarted, kSteamPid);
    QVERIFY(authorizes(kGamePid, kTf2cGame));

    world.run(kHelperPid, kTf2cHelper, kGameStarted.addSecs(3), kGamePid);
    QVERIFY(!authorizes(kHelperPid, kTf2cHelper));
    QVERIFY(authorizes(kGamePid, kTf2cGame));
    // The game crashes: its orphaned crash handler is still not the game.
    world.exit(kGamePid);
    QVERIFY(!authorizes(kHelperPid, kTf2cHelper));
    world.exit(kHelperPid);

    // Two programs from the folder that a launcher started: neither is
    // authorized until only one remains.
    world.run(kGamePid, kTf2cGame, kGameStarted, kSteamPid);
    world.run(kHelperPid, kTf2cHelper, kGameStarted.addSecs(-3), kSteamPid);
    QVERIFY(!authorizes(kHelperPid, kTf2cHelper));
    QVERIFY(!authorizes(kGamePid, kTf2cGame));
    world.exit(kHelperPid);
    QVERIFY(authorizes(kGamePid, kTf2cGame));

    // A reused parent pid: the process now holding it started after the
    // helper, so it did not start the helper.
    world.run(kHelperPid, kTf2cHelper, kGameStarted.addSecs(-3), 7777);
    world.run(7777, QStringLiteral("C:/Tools/other.exe"), kGameStarted.addSecs(60), 4);
    QVERIFY(!authorizes(kHelperPid, kTf2cHelper));
    QVERIFY(authorizes(kGamePid, kTf2cGame));
    // A parent GameHQ cannot inspect proves nothing either.
    world.facts[7777].startedUtc = kGameStarted.addSecs(-60);
    world.facts[7777].executablePath.clear();
    QVERIFY(!authorizes(kHelperPid, kTf2cHelper));
    world.facts[7777].executablePath = QStringLiteral("C:/Tools/other.exe");
    // ...while a readable, older parent outside the folder makes it a second
    // launcher-started program: ambiguous, so neither.
    QVERIFY(!authorizes(kHelperPid, kTf2cHelper));
    QVERIFY(!authorizes(kGamePid, kTf2cGame));
    world.exit(kHelperPid);
    world.exit(7777);

    // Windows does not list the game (the listing failed): nothing is authorized.
    world.exit(kGamePid);
    QVERIFY(!context.matchForeground(kGamePid, kTf2cGame, false, descends, kGameStarted, world.lookup(),
                                     world.list()).authorizesWindowedCapture());
    // Listed without a parent: nothing proves a launcher started it.
    world.run(kGamePid, kTf2cGame, kGameStarted, 0);
    QVERIFY(!authorizes(kGamePid, kTf2cGame));
}

// Reviewer, Beta 9: a target that only the folder match made capturable must
// prove that again on every retention check. Passing its stored isGame back
// in let the weak install-folder identity keep it after the authorization
// had gone.
void IntegrationServiceTest::withdrawnAuthorizationIsNotRetainedByTheFolder()
{
    const auto noParent = [](quint32, quint32) { return false; };
    ProcessWorld world;
    runTf2cAsLogged(world);
    integration::ExternalGameContext context;
    context.setClockForTesting([] { return kConnected; });
    QString error;
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{tf2cSnapshot(kStubPid)}, error),
             qPrintable(error));
    const auto recheck = [&](bool alreadyGame) {
        return context.matchForeground(kGamePid, kTf2cGame, alreadyGame, noParent, kGameStarted,
                                       world.lookup(), world.list());
    };
    const auto granted = recheck(false);
    QVERIFY(granted.authorizesWindowedCapture());
    const QString source = granted.session.sourceId;
    const QString session = granted.session.sessionId;
    const QString id = granted.session.playniteGameId;
    // GameDetector re-checks with the heuristic's own verdict (not a game)
    // and requires the windowed authorization again.
    QVERIFY(integration::retainsExternalIdentity(recheck(false), true, source, session, id));

    // The reported process changes to a program running outside the folder.
    world.run(kStubPid, QStringLiteral("C:/Tools/other.exe"), kGameStarted, kSteamPid);
    QVERIFY(!integration::retainsExternalIdentity(recheck(false), true, source, session, id));
    // The Beta 9 check (stored isGame passed back, any confidence) kept it.
    QVERIFY(integration::retainsExternalIdentity(recheck(true), false, source, session, id));
    // A running reported process GameHQ cannot inspect does not keep it either.
    world.facts[kStubPid].executablePath.clear();
    QVERIFY(!integration::retainsExternalIdentity(recheck(false), true, source, session, id));
    world.exit(kStubPid);
    QVERIFY(integration::retainsExternalIdentity(recheck(false), true, source, session, id));

    // A helper from the folder that Steam started too: ambiguous, so withdrawn.
    world.run(kHelperPid, kTf2cHelper, kGameStarted.addSecs(2), kSteamPid);
    QVERIFY(!integration::retainsExternalIdentity(recheck(false), true, source, session, id));
    world.exit(kHelperPid);

    // The match becomes ambiguous: a second launch holds the same folder.
    QJsonObject second = tf2cSnapshot(0);
    second[QStringLiteral("sessionId")] = QStringLiteral("second");
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{tf2cSnapshot(kStubPid), second}, error),
             qPrintable(error));
    QVERIFY(!integration::retainsExternalIdentity(recheck(false), true, source, session, id));
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{tf2cSnapshot(kStubPid)}, error),
             qPrintable(error));
    QVERIFY(integration::retainsExternalIdentity(recheck(false), true, source, session, id));

    // Without its own start time the folder cannot date the process.
    QVERIFY(!integration::retainsExternalIdentity(
        context.matchForeground(kGamePid, kTf2cGame, false, noParent, QDateTime(), world.lookup(),
                                world.list()),
        true, source, session, id));

    // An exact process match keeps it, but only for the same launch.
    const integration::ExternalGameMatch exact{ integration::MatchConfidence::ExactProcess, granted.session };
    QVERIFY(integration::retainsExternalIdentity(exact, true, source, session, id));
    QVERIFY(!integration::retainsExternalIdentity(exact, true, source, QStringLiteral("other"), id));
    // A folder hint never keeps a match-granted authorization, only a label.
    const integration::ExternalGameMatch hint{ integration::MatchConfidence::InstallDirectory, granted.session };
    QVERIFY(!integration::retainsExternalIdentity(hint, true, source, session, id));
    QVERIFY(integration::retainsExternalIdentity(hint, false, source, session, id));
}

// The match line is keyed on the foreground process and on stateVersion(), so
// a Playnite update while the same game keeps the foreground is explained again
// (#43): every session change must bump the version and change the explanation.
void IntegrationServiceTest::sessionChangesAreReexplainedForTheSameProcess()
{
    integration::ExternalGameContext context;
    const QString source = QStringLiteral("GameHQ.Playnite");
    const QString folder = QStringLiteral("E:/Games/Steam/steamapps/common/Team Fortress 2 Classified");
    const QString game = folder + QStringLiteral("/tf2classified_win64.exe");
    const quint32 gamePid = 31528;
    const QDateTime starting = QDateTime(QDate(2026, 11, 28), QTime(10, 59, 46), QTimeZone::UTC);
    const auto noParent = [](quint32, quint32) { return false; };
    const auto explain = [&] {
        return context.explainForeground(gamePid, game, noParent, starting.addSecs(3));
    };
    QJsonObject session{
        { QStringLiteral("sessionId"), QStringLiteral("tf2c-launch") },
        { QStringLiteral("name"), QStringLiteral("Team Fortress 2 Classified") },
        { QStringLiteral("installDirectory"), folder },
        { QStringLiteral("occurredAtUtc"), starting.toString(Qt::ISODate) }
    };
    QString error;
    quint64 version = context.stateVersion();
    const auto bumped = [&] {
        const quint64 now = context.stateVersion();
        const bool changed = now != version;
        version = now;
        return changed;
    };

    QVERIFY(context.upsert(source, session, QStringLiteral("starting"), error));
    QVERIFY(bumped());
    const QString whileStarting = explain();
    QVERIFY2(whileStarting.contains(QStringLiteral("starting: pid none")), qPrintable(whileStarting));

    // Same session reaches "started" with the game's pid: same foreground
    // process, new Playnite view, new explanation.
    session[QStringLiteral("startedProcessId")] = int(gamePid);
    QVERIFY(context.upsert(source, session, QStringLiteral("started"), error));
    QVERIFY(bumped());
    QVERIFY2(explain().contains(QStringLiteral("started: pid 31528 (this process)")), qPrintable(explain()));
    QVERIFY(explain() != whileStarting);

    // A reconnect snapshot and a stop are session changes too.
    const QJsonObject snapshot = session;
    QVERIFY(context.replaceSource(source, QJsonArray{ snapshot }, error));
    QVERIFY(bumped());
    QVERIFY(context.remove(source, QStringLiteral("tf2c-launch")));
    QVERIFY(bumped());
    QCOMPARE(explain(), QStringLiteral("no Playnite game is running"));

    // Reads never bump it.
    explain();
    context.sessions();
    QVERIFY(!bumped());
}

void IntegrationServiceTest::diagnosticLogBudgetBoundsEachWindow()
{
    integration::DiagnosticLogBudget budget(3, 1000);
    bool report = true;
    for (int i = 0; i < 3; ++i) {
        QVERIFY(budget.allow(5000 + i, report));
        QVERIFY(!report);
    }
    QVERIFY(!budget.allow(5500, report));
    QVERIFY(!report);
    QVERIFY(!budget.allow(5999, report));
    // A new window allows lines again and reports the drop once.
    QVERIFY(budget.allow(6000, report));
    QVERIFY(report);
    QVERIFY(budget.allow(6001, report));
    QVERIFY(!report);
    // A window without drops reports nothing.
    QVERIFY(budget.allow(7500, report));
    QVERIFY(!report);
}

void IntegrationServiceTest::clearingAnUnknownSourceIsNotAChange()
{
    integration::ExternalGameContext context;
    QSignalSpy changed(&context, &integration::ExternalGameContext::changed);
    const quint64 before = context.stateVersion();
    context.clearSource(QStringLiteral("GameHQ.Playnite"));
    QCOMPARE(changed.count(), 0);
    QCOMPARE(context.stateVersion(), before);

    QString error;
    QVERIFY(context.upsert(QStringLiteral("GameHQ.Playnite"),
                           QJsonObject{ { QStringLiteral("sessionId"), QStringLiteral("one") },
                                        { QStringLiteral("name"), QStringLiteral("Game") } },
                           QStringLiteral("starting"), error));
    changed.clear();
    context.clearSource(QStringLiteral("GameHQ.Playnite"));
    QCOMPARE(changed.count(), 1);
    QVERIFY(context.stateVersion() != before);
}

QTEST_GUILESS_MAIN(IntegrationServiceTest)
#include "tst_integrationservice.moc"
