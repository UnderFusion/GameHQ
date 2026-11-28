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
    void folderMatchVouchesForOneProcessAtATime();
    void withdrawnAuthorizationIsNotRetainedByTheFolder();
    void lifecycleLogLinesAreSafeAndBounded();
    void sessionChangesAreReexplainedForTheSameProcess();
    void diagnosticLogBudgetBoundsEachWindow();
    void clearingAnUnknownSourceIsNotAChange();
    void xboxShellFallbackStaysNarrow();
    void overlappingPlayniteReconnectKeepsLiveState();
    void handlerDisconnectDuringBufferedFramesIsSafe();
    void sessionsPerSourceAreCappedOldestFirst();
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
    const auto match = [&](quint32 pid, const QString& path, const QDateTime& started) {
        return context.matchForeground(pid, path, false, {}, started);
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

    // A launch that named its process or executable keeps the stricter rules.
    session[QStringLiteral("startedProcessId")] = 123;
    QVERIFY(context.upsert(source, session, QStringLiteral("started"), error));
    QVERIFY(!match(99, game, starting.addSecs(20)).authorizesWindowedCapture());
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
    const auto match = [&](const QDateTime& started) {
        return context.matchForeground(4242, game, false, {}, started);
    };
    const integration::ExternalGameMatch launched = match(starting.addSecs(25));
    QCOMPARE(launched.confidence, integration::MatchConfidence::LaunchedInstallDirectory);
    QVERIFY(launched.authorizesWindowedCapture());
    QCOMPARE(launched.session.name, QStringLiteral("Team Fortress 2 Classified"));
    QVERIFY(!match(starting.addSecs(-30)).authorizesWindowedCapture());
    QVERIFY(!context.matchForeground(4242, QStringLiteral("D:\\SteamLibrary\\steam.exe"), false, {},
                                     starting.addSecs(25)).authorizesWindowedCapture());

    // The plugin's reconnect snapshot carries neither phase nor time.
    QJsonObject snapshot = message;
    snapshot.remove(QStringLiteral("occurredAtUtc"));
    QVERIFY2(context.replaceSource(source, QJsonArray{snapshot}, error), qPrintable(error));
    QVERIFY(match(starting.addSecs(25)).authorizesWindowedCapture());

    // GameHQ started after the launch: the snapshot is all it knows, and
    // without launch timing nothing proves which program is the game.
    integration::ExternalGameContext late;
    QVERIFY2(late.replaceSource(source, QJsonArray{snapshot}, error), qPrintable(error));
    QVERIFY(!late.matchForeground(4242, game, false, {}, starting.addSecs(25))
                 .authorizesWindowedCapture());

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

// #43 Beta 8 log: Playnite's plugin connected after TF2 Classified had started,
// so the session arrived only in a reconnect snapshot (no event times), naming
// pid 30452, a process that was neither the game nor its ancestor: a launch
// stub that restarted the game through Steam. The game's folder and its start
// shortly before the snapshot identify it; nothing else does.
void IntegrationServiceTest::snapshotOnlySteamRestartMatchesTheGame()
{
    const QString source = QStringLiteral("GameHQ.Playnite");
    const QString folder = QStringLiteral("E:/Games/Steam/steamapps/common/Team Fortress 2 Classified");
    const QString game = QStringLiteral(
        "E:\\Games\\Steam\\steamapps\\common\\Team Fortress 2 Classified\\tf2classified_win64.exe");
    const quint32 gamePid = 33032;
    const quint32 reportedPid = 30452;
    const QDateTime gameStarted = QDateTime(QDate(2026, 11, 28), QTime(19, 10, 28, 262), QTimeZone::UTC);
    const QDateTime connected = QDateTime(QDate(2026, 11, 28), QTime(19, 10, 44, 555), QTimeZone::UTC);
    const auto noParent = [](quint32, quint32) { return false; };
    integration::ReportedProcess reported; // exited
    const integration::ProcessLookup lookup = [&](quint32 pid) {
        return pid == reportedPid ? reported : integration::ReportedProcess{};
    };
    const QJsonObject snapshot{
        { QStringLiteral("sessionId"), QStringLiteral("bb9eddb2-0000-4000-8000-000000000000") },
        { QStringLiteral("name"), QStringLiteral("Team Fortress 2 Classified") },
        { QStringLiteral("sourceName"), QStringLiteral("Steam") },
        { QStringLiteral("installDirectory"), folder },
        { QStringLiteral("startedProcessId"), int(reportedPid) }
    };
    QDateTime now = connected;
    integration::ExternalGameContext context;
    context.setClockForTesting([&] { return now; });
    QString error;
    QVERIFY2(context.replaceSource(source, QJsonArray{snapshot}, error), qPrintable(error));
    now = connected.addSecs(1); // the first screenshot after the snapshot
    const auto match = [&](const QString &path, const QDateTime &started,
                           const integration::ProcessLookup &facts) {
        return context.matchForeground(gamePid, path, false, noParent, started, facts);
    };

    // The reported stub has exited: the game started 16 s before the snapshot.
    const auto handedOff = match(game, gameStarted, lookup);
    QCOMPARE(handedOff.confidence, integration::MatchConfidence::LaunchedInstallDirectory);
    QVERIFY(handedOff.authorizesWindowedCapture());
    QCOMPARE(handedOff.session.name, QStringLiteral("Team Fortress 2 Classified"));
    const QString explained = context.explainForeground(gamePid, game, noParent, gameStarted, lookup);
    QVERIFY2(explained.contains(QStringLiteral("pid 30452 (another process, exited)")), qPrintable(explained));
    QVERIFY2(explained.contains(QStringLiteral("process start 16.3 s before the snapshot")),
             qPrintable(explained));

    // Without being able to check the reported process nothing changes.
    QCOMPARE(match(game, gameStarted, {}).confidence, integration::MatchConfidence::None);

    // A program from another folder, or the game's folder long before the
    // snapshot (GameHQ restarted mid-session), is not this launch.
    QVERIFY(!match(QStringLiteral("E:/Games/Steam/steam.exe"), gameStarted, lookup)
                 .authorizesWindowedCapture());
    QVERIFY(!match(game, connected.addSecs(-11 * 60), lookup).authorizesWindowedCapture());
    QVERIFY(!match(game, connected.addSecs(11 * 60), lookup).authorizesWindowedCapture());

    // The pid now belongs to an unrelated running program: it contradicts the folder.
    reported.running = true;
    reported.executablePath = QStringLiteral("C:/Windows/System32/notepad.exe");
    reported.startedUtc = gameStarted.addSecs(-2);
    QCOMPARE(match(game, gameStarted, lookup).confidence, integration::MatchConfidence::None);
    QVERIFY2(context.explainForeground(gamePid, game, noParent, gameStarted, lookup)
                 .contains(QStringLiteral("running outside the install folder")),
             qPrintable(context.explainForeground(gamePid, game, noParent, gameStarted, lookup)));
    // A running process GameHQ cannot inspect does not vouch for the folder.
    reported.executablePath.clear();
    QCOMPARE(match(game, gameStarted, lookup).confidence, integration::MatchConfidence::None);

    // A launcher still open in the game's folder dates the launch itself.
    reported.executablePath = folder + QStringLiteral("/tf2classified.exe");
    QCOMPARE(match(game, gameStarted, lookup).confidence,
             integration::MatchConfidence::LaunchedInstallDirectory);
    QVERIFY2(context.explainForeground(gamePid, game, noParent, gameStarted, lookup)
                 .contains(QStringLiteral("2.0 s after the reported process")),
             qPrintable(context.explainForeground(gamePid, game, noParent, gameStarted, lookup)));
    QVERIFY(!match(game, reported.startedUtc.addSecs(-30), lookup).authorizesWindowedCapture());
    reported = {};

    // A second session holding the same folder makes it ambiguous.
    QJsonObject second = snapshot;
    second[QStringLiteral("sessionId")] = QStringLiteral("second-session");
    second.remove(QStringLiteral("startedProcessId"));
    QVERIFY2(context.replaceSource(source, QJsonArray{snapshot, second}, error), qPrintable(error));
    QCOMPARE(match(game, gameStarted, lookup).confidence, integration::MatchConfidence::None);

    // A later snapshot keeps the time GameHQ first saw the launch.
    QVERIFY2(context.replaceSource(source, QJsonArray{snapshot}, error), qPrintable(error));
    now = connected.addSecs(30 * 60);
    QVERIFY2(context.replaceSource(source, QJsonArray{snapshot}, error), qPrintable(error));
    QCOMPARE(match(game, gameStarted, lookup).confidence,
             integration::MatchConfidence::LaunchedInstallDirectory);
    QCOMPARE(context.sessions().constFirst().firstSeenAtUtc, connected);
}

namespace
{
const QString kTf2cSource = QStringLiteral("GameHQ.Playnite");
const QString kTf2cFolder = QStringLiteral("E:/Games/Steam/steamapps/common/Team Fortress 2 Classified");
const QString kTf2cGame = kTf2cFolder + QStringLiteral("/tf2classified_win64.exe");
const QString kTf2cHelper = kTf2cFolder + QStringLiteral("/bin/crashhandler.exe");

QJsonObject tf2cSnapshot(quint32 reportedPid)
{
    QJsonObject snapshot{
        { QStringLiteral("sessionId"), QStringLiteral("tf2c") },
        { QStringLiteral("playniteGameId"), QStringLiteral("tf2c-game") },
        { QStringLiteral("name"), QStringLiteral("Team Fortress 2 Classified") },
        { QStringLiteral("installDirectory"), kTf2cFolder }
    };
    if (reportedPid)
        snapshot[QStringLiteral("startedProcessId")] = int(reportedPid);
    return snapshot;
}
} // namespace

// Reviewer, Beta 9: a folder-only snapshot match must not vouch for every
// program in the folder. It vouches for one process per launch, started no
// later than shortly after GameHQ first heard of the launch, and frees the
// launch only when that process exits or its pid is reused.
void IntegrationServiceTest::folderMatchVouchesForOneProcessAtATime()
{
    const QDateTime connected = QDateTime(QDate(2026, 11, 28), QTime(19, 10, 44), QTimeZone::UTC);
    const QDateTime gameStarted = connected.addSecs(-16);
    const quint32 gamePid = 33032, helperPid = 41000, stubPid = 30452;
    const auto noParent = [](quint32, quint32) { return false; };
    QHash<quint32, integration::ReportedProcess> running; // the stub is absent: it exited
    integration::ReportedProcess game;
    game.running = true;
    game.executablePath = kTf2cGame;
    game.startedUtc = gameStarted;
    running.insert(gamePid, game);
    const integration::ProcessLookup lookup = [&](quint32 pid) { return running.value(pid); };
    QDateTime now = connected;
    integration::ExternalGameContext context;
    context.setClockForTesting([&] { return now; });
    QString error;
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{tf2cSnapshot(stubPid)}, error),
             qPrintable(error));
    const auto match = [&](quint32 pid, const QString &path, const QDateTime &started,
                           const integration::ProcessLookup &facts) {
        return context.matchForeground(pid, path, false, noParent, started, facts).confidence;
    };
    using integration::MatchConfidence;

    // A bundled program started after the snapshot is not what the launch
    // started, even with the launch unclaimed (Beta 9 allowed ten minutes).
    QCOMPARE(match(helperPid, kTf2cHelper, connected.addSecs(60), lookup), MatchConfidence::None);

    // The game claims the launch, and keeps matching.
    QCOMPARE(match(gamePid, kTf2cGame, gameStarted, lookup), MatchConfidence::LaunchedInstallDirectory);
    QCOMPARE(match(gamePid, kTf2cGame, gameStarted, lookup), MatchConfidence::LaunchedInstallDirectory);
    // A helper started shortly before or after the snapshot cannot share it.
    QCOMPARE(match(helperPid, kTf2cHelper, connected.addSecs(-3), lookup), MatchConfidence::None);
    QCOMPARE(match(helperPid, kTf2cHelper, connected.addSecs(5), lookup), MatchConfidence::None);
    // Nor can anything while the holder cannot be checked.
    QCOMPARE(match(helperPid, kTf2cHelper, connected.addSecs(-3), {}), MatchConfidence::None);
    // A running holder whose start time cannot be read still holds it.
    running[gamePid].startedUtc = QDateTime();
    QCOMPARE(match(helperPid, kTf2cHelper, connected.addSecs(-3), lookup), MatchConfidence::None);

    // The game's pid now belongs to another program (reuse): the launch is free.
    running[gamePid].startedUtc = connected.addSecs(120);
    running[gamePid].executablePath = QStringLiteral("C:/Windows/System32/notepad.exe");
    QCOMPARE(match(helperPid, kTf2cHelper, connected.addSecs(-3), lookup),
             MatchConfidence::LaunchedInstallDirectory);
    // While the helper runs and holds it, the old game identity no longer matches.
    integration::ReportedProcess helper;
    helper.running = true;
    helper.executablePath = kTf2cHelper;
    helper.startedUtc = connected.addSecs(-3);
    running.insert(helperPid, helper);
    QCOMPARE(match(gamePid, kTf2cGame, gameStarted, lookup), MatchConfidence::None);

    // The helper exits: the game, restarted by Steam within the slack, claims it again.
    running.remove(helperPid);
    running.remove(gamePid);
    const QDateTime restarted = connected.addSecs(20);
    QCOMPARE(match(gamePid, kTf2cGame, restarted, lookup), MatchConfidence::LaunchedInstallDirectory);

    // Playnite drops the launch, and its claim with it; a new launch starts free.
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{}, error), qPrintable(error));
    QCOMPARE(match(gamePid, kTf2cGame, restarted, lookup), MatchConfidence::None);
    running.insert(gamePid, game); // the old game is still running
    now = connected.addSecs(30 * 60);
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{tf2cSnapshot(stubPid)}, error),
             qPrintable(error));
    QCOMPARE(match(helperPid, kTf2cHelper, now.addSecs(-10), lookup),
             MatchConfidence::LaunchedInstallDirectory);
}

// Reviewer, Beta 9: a target that only the folder match made capturable must
// prove that again on every retention check. Passing its stored isGame back
// in let the weak install-folder identity keep it after the authorization
// had gone.
void IntegrationServiceTest::withdrawnAuthorizationIsNotRetainedByTheFolder()
{
    const QDateTime connected = QDateTime(QDate(2026, 11, 28), QTime(19, 10, 44), QTimeZone::UTC);
    const QDateTime gameStarted = connected.addSecs(-16);
    const quint32 gamePid = 33032, stubPid = 30452;
    const auto noParent = [](quint32, quint32) { return false; };
    integration::ReportedProcess stub; // exited
    const integration::ProcessLookup lookup = [&](quint32 pid) {
        return pid == stubPid ? stub : integration::ReportedProcess{};
    };
    QDateTime now = connected;
    integration::ExternalGameContext context;
    context.setClockForTesting([&] { return now; });
    QString error;
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{tf2cSnapshot(stubPid)}, error),
             qPrintable(error));
    const auto granted = context.matchForeground(gamePid, kTf2cGame, false, noParent, gameStarted, lookup);
    QVERIFY(granted.authorizesWindowedCapture());
    const QString source = granted.session.sourceId;
    const QString session = granted.session.sessionId;
    const QString id = granted.session.playniteGameId;
    // GameDetector now re-checks with the heuristic's own verdict (not a game)
    // and requires the windowed authorization again.
    const auto recheck = [&](bool alreadyGame) {
        return context.matchForeground(gamePid, kTf2cGame, alreadyGame, noParent, gameStarted, lookup);
    };
    QVERIFY(integration::retainsExternalIdentity(recheck(false), true, source, session, id));

    // The reported process changes to a program running outside the folder.
    stub.running = true;
    stub.executablePath = QStringLiteral("C:/Tools/other.exe");
    stub.startedUtc = gameStarted;
    QVERIFY(!integration::retainsExternalIdentity(recheck(false), true, source, session, id));
    // The Beta 9 check (stored isGame passed back, any confidence) kept it.
    QVERIFY(integration::retainsExternalIdentity(recheck(true), false, source, session, id));
    // A running reported process GameHQ cannot inspect does not keep it either.
    stub.executablePath.clear();
    QVERIFY(!integration::retainsExternalIdentity(recheck(false), true, source, session, id));
    stub = {};
    QVERIFY(integration::retainsExternalIdentity(recheck(false), true, source, session, id));

    // The match becomes ambiguous: a second launch holds the same folder.
    QJsonObject second = tf2cSnapshot(0);
    second[QStringLiteral("sessionId")] = QStringLiteral("second");
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{tf2cSnapshot(stubPid), second}, error),
             qPrintable(error));
    QVERIFY(!integration::retainsExternalIdentity(recheck(false), true, source, session, id));
    QVERIFY2(context.replaceSource(kTf2cSource, QJsonArray{tf2cSnapshot(stubPid)}, error),
             qPrintable(error));
    QVERIFY(integration::retainsExternalIdentity(recheck(false), true, source, session, id));

    // Without its own start time the folder cannot date the process.
    QVERIFY(!integration::retainsExternalIdentity(
        context.matchForeground(gamePid, kTf2cGame, false, noParent, QDateTime(), lookup), true,
        source, session, id));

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
