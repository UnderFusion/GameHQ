// aud3-b3: GameDetector's capture policy without a desktop, a window or a game.
//
// shouldCapture() decides, per capture.mode, whether the foreground window may
// be recorded at all. It is pure over the ForegroundGame facts and the config,
// so every mode is pinned here exhaustively; the parts that need a real window
// (current(), windowMatchesProcess) stay in tst_captureacknowledgement.
#include "games/GameDetector.h"
#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"
#include "core/GameIdentity.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

namespace {

ForegroundGame window(int w = 1280, int h = 720)
{
    ForegroundGame g;
    g.valid = true;
    g.w = w;
    g.h = h;
    g.pid = 4242;
    g.processStarted = 133000000000000000ull;
    g.hwnd = reinterpret_cast<void*>(quintptr(0x10010));   // never dereferenced here
    g.processName = QStringLiteral("game.exe");
    return g;
}

ForegroundGame game() { ForegroundGame g = window(); g.isGame = true; return g; }

} // namespace

class GameDetectorPolicyTest : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> dir;
    std::unique_ptr<ConfigManager> config;

    void setMode(const QString& mode) { config->setValue(ConfigKeys::CaptureMode, mode); }

    // A real executable file, so the whitelist goes through the same
    // canonicalisation ConfigManager applies when the user allows it.
    QString makeExecutable(const QString& name)
    {
        const QString path = dir->filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly))
            return {};
        file.write("MZ");
        return path;
    }

private slots:
    void init()
    {
        dir = std::make_unique<QTemporaryDir>();
        QVERIFY(dir->isValid());
        config = std::make_unique<ConfigManager>(dir->filePath(QStringLiteral("config.json")));
    }

    void cleanup()
    {
        config.reset();
        dir.reset();
    }

    void noWindowOrAnEmptyRectIsNeverCaptured_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::newRow("only_in_games") << QStringLiteral("only_in_games");
        QTest::newRow("whitelist") << QStringLiteral("whitelist");
        QTest::newRow("always") << QStringLiteral("always");
    }

    void noWindowOrAnEmptyRectIsNeverCaptured()
    {
        QFETCH(QString, mode);
        setMode(mode);
        ForegroundGame invalid = game();
        invalid.valid = false;
        QVERIFY(!GameDetector::shouldCapture(invalid, config.get()));
        QVERIFY(!GameDetector::shouldCapture(window(0, 720), config.get()));
        QVERIFY(!GameDetector::shouldCapture(window(1280, 0), config.get()));
        QVERIFY(!GameDetector::shouldCapture(window(-1, 720), config.get()));
        ForegroundGame empty = game();
        empty.w = 0;
        QVERIFY(!GameDetector::shouldCapture(empty, config.get()));
    }

    void onlyInGamesFollowsTheHeuristic()
    {
        setMode(QStringLiteral("only_in_games"));
        QVERIFY(GameDetector::shouldCapture(game(), config.get()));
        QVERIFY(!GameDetector::shouldCapture(window(), config.get()));
        // Shell, system and GameHQ surfaces lose even if the heuristic said game.
        ForegroundGame excluded = game();
        excluded.isExcludedProcess = true;
        QVERIFY(!GameDetector::shouldCapture(excluded, config.get()));
        ForegroundGame overlay = game();
        overlay.isOverlaySurface = true;
        QVERIFY(!GameDetector::shouldCapture(overlay, config.get()));
        // Fullscreen is a heuristic input, not a permission of its own.
        ForegroundGame fullscreen = window();
        fullscreen.isFullscreen = true;
        QVERIFY(!GameDetector::shouldCapture(fullscreen, config.get()));
    }

    void withoutAConfigTheDefaultIsOnlyInGames()
    {
        QVERIFY(GameDetector::shouldCapture(game(), nullptr));
        QVERIFY(!GameDetector::shouldCapture(window(), nullptr));
        ForegroundGame excluded = game();
        excluded.isExcludedProcess = true;
        QVERIFY(!GameDetector::shouldCapture(excluded, nullptr));
    }

    void anUnknownModeFallsBackToTheHeuristic()
    {
        setMode(QStringLiteral("not-a-mode"));
        QVERIFY(GameDetector::shouldCapture(game(), config.get()));
        QVERIFY(!GameDetector::shouldCapture(window(), config.get()));
    }

    void alwaysCapturesAnyVisibleRectIncludingShellSurfaces()
    {
        setMode(QStringLiteral("always"));
        QVERIFY(GameDetector::shouldCapture(window(), config.get()));
        ForegroundGame excluded = window();
        excluded.isExcludedProcess = true;
        QVERIFY(GameDetector::shouldCapture(excluded, config.get()));
        ForegroundGame overlay = window();
        overlay.isOverlaySurface = true;
        QVERIFY(GameDetector::shouldCapture(overlay, config.get()));
    }

    void whitelistMatchesTheCanonicalExecutableOnly()
    {
        setMode(QStringLiteral("whitelist"));
        const QString allowed = makeExecutable(QStringLiteral("Allowed Game.exe"));
        const QString other = makeExecutable(QStringLiteral("Other Game.exe"));
        QVERIFY(!allowed.isEmpty() && !other.isEmpty());

        // An empty list allows nothing, not even a heuristic game.
        ForegroundGame candidate = game();
        candidate.executablePath = allowed;
        QVERIFY(!GameDetector::shouldCapture(candidate, config.get()));

        QVERIFY(config->setCaptureExecutableAllowed(allowed, true));
        QVERIFY(GameDetector::shouldCapture(candidate, config.get()));
        // The heuristic does not matter in this mode: path is the permission.
        ForegroundGame notAGame = window();
        notAGame.executablePath = allowed;
        QVERIFY(GameDetector::shouldCapture(notAGame, config.get()));
        // Another spelling of the same file (separators, case) still matches.
        ForegroundGame respelled = window();
        respelled.executablePath = QDir::toNativeSeparators(allowed).toUpper();
        QVERIFY(GameDetector::shouldCapture(respelled, config.get()));

        ForegroundGame otherGame = game();
        otherGame.executablePath = other;
        QVERIFY(!GameDetector::shouldCapture(otherGame, config.get()));
        // A relative or missing path can never prove it is the allowed file.
        ForegroundGame relative = window();
        relative.executablePath = QStringLiteral("Allowed Game.exe");
        QVERIFY(!GameDetector::shouldCapture(relative, config.get()));
        ForegroundGame unknown = window();
        QVERIFY(!GameDetector::shouldCapture(unknown, config.get()));
        // Shell and overlay surfaces stay excluded even when listed.
        ForegroundGame excluded = notAGame;
        excluded.isExcludedProcess = true;
        QVERIFY(!GameDetector::shouldCapture(excluded, config.get()));
        ForegroundGame overlay = notAGame;
        overlay.isOverlaySurface = true;
        QVERIFY(!GameDetector::shouldCapture(overlay, config.get()));

        // Removing it takes the permission away again.
        QVERIFY(config->setCaptureExecutableAllowed(
            config->value(ConfigKeys::CaptureAllowedExecutables).toStringList().constFirst(), false));
        QVERIFY(!GameDetector::shouldCapture(candidate, config.get()));
    }

    void sameCaptureTargetNeedsTheSameWindowProcessAndIdentity()
    {
        const ForegroundGame a = game();
        QVERIFY(GameDetector::sameCaptureTarget(a, a));

        ForegroundGame invalid = a;
        invalid.valid = false;
        QVERIFY(!GameDetector::sameCaptureTarget(a, invalid));
        QVERIFY(!GameDetector::sameCaptureTarget(invalid, a));

        ForegroundGame noWindow = a;
        noWindow.hwnd = nullptr;
        QVERIFY(!GameDetector::sameCaptureTarget(noWindow, noWindow));
        ForegroundGame otherWindow = a;
        otherWindow.hwnd = reinterpret_cast<void*>(quintptr(0x20020));
        QVERIFY(!GameDetector::sameCaptureTarget(a, otherWindow));

        ForegroundGame noPid = a;
        noPid.pid = 0;
        QVERIFY(!GameDetector::sameCaptureTarget(noPid, noPid));
        ForegroundGame relaunched = a;   // pid reuse: same number, new process
        relaunched.processStarted += 1;
        QVERIFY(!GameDetector::sameCaptureTarget(a, relaunched));

        ForegroundGame playnite = a;
        playnite.hasExternalIdentity = true;
        playnite.externalSource = QStringLiteral("playnite");
        playnite.externalSessionId = QStringLiteral("session-1");
        playnite.externalId = QStringLiteral("game-1");
        QVERIFY(!GameDetector::sameCaptureTarget(a, playnite));
        QVERIFY(GameDetector::sameCaptureTarget(playnite, playnite));
        ForegroundGame nextSession = playnite;
        nextSession.externalSessionId = QStringLiteral("session-2");
        QVERIFY(!GameDetector::sameCaptureTarget(playnite, nextSession));

        // Display-only facts do not make it a different target.
        ForegroundGame renamed = a;
        renamed.gameName = QStringLiteral("Another title");
        renamed.windowTitle = QStringLiteral("Paused");
        renamed.w = 640;
        renamed.isFullscreen = !a.isFullscreen;
        QVERIFY(GameDetector::sameCaptureTarget(a, renamed));
    }

    // The pure early exits of the retention check: none of these reach the
    // window or process lookups.
    void retentionRefusesSurfacesThatAreNeverTargets()
    {
        setMode(QStringLiteral("only_in_games"));
        ForegroundGame excluded = game();
        excluded.isExcludedProcess = true;
        QVERIFY(!GameDetector::canRetainCaptureTarget(excluded, config.get()));
        ForegroundGame overlay = game();
        overlay.isOverlaySurface = true;
        QVERIFY(!GameDetector::canRetainCaptureTarget(overlay, config.get()));
        ForegroundGame menu = game();
        menu.isPlaynitePauseMenu = true;
        QVERIFY(!GameDetector::canRetainCaptureTarget(menu, config.get()));
        QVERIFY(!GameDetector::canRetainCaptureTarget(window(), config.get()));
        QVERIFY(!GameDetector::canRetainBehindPauseMenu(window(), game(), config.get()));
    }

    void eligibilityLineIsLogSafe()
    {
        setMode(QStringLiteral("always"));
        ForegroundGame g = game();
        g.windowTitle = QStringLiteral("Secret document - Editor");
        g.isFullscreen = true;
        const QString line = GameDetector::describeEligibility(g, config.get());
        QVERIFY(!line.contains(g.windowTitle));
        QVERIFY(line.contains(QStringLiteral("game.exe")));
        QVERIFY(line.contains(QStringLiteral("1280x720 fullscreen")));
        QVERIFY(line.contains(QStringLiteral("capture mode always")));
        ForegroundGame none;
        QCOMPARE(GameDetector::describeEligibility(none, config.get()),
                 QStringLiteral("no foreground window"));
        QVERIFY(GameDetector::describeEligibility(g, nullptr)
                    .contains(QStringLiteral("capture mode only_in_games")));
    }
};

QTEST_GUILESS_MAIN(GameDetectorPolicyTest)
#include "tst_gamedetectorpolicy.moc"
