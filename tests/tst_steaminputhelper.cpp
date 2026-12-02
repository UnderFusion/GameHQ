// aud3-b3: SteamInputHelper, the QObject behind Settings > Input > Steam Input.
//
// SteamInputAdvice (pure ack/pending rules) has its own suite; this one drives
// the helper through its injected providers against a fake Steam library in a
// temporary folder: no Steam install, no URL ever opened, no notification
// shown. It pins when the helper advises, notifies once, and how review and
// hide-for-game persist.
#include "ui/SteamInputHelper.h"

#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"
#include "input/ControlId.h"
#include "input/SteamInputAdvice.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

class SteamInputHelperTest : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> dir;
    std::unique_ptr<ConfigManager> config;
    QString steamExe;
    QString otherExe;
    QString executable;
    QStringList bound;
    QStringList opened;
    QStringList notices;

    static bool write(const QString& path, const QByteArray& bytes)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    }

    std::unique_ptr<SteamInputHelper> makeHelper()
    {
        SteamInputHelper::Providers providers;
        providers.gameExecutable = [this] { return executable; };
        providers.gameName = [] { return QStringLiteral("Fixture Game"); };
        providers.boundControls = [this] { return bound; };
        providers.openUrl = [this](const QString& url) { opened.append(url); return true; };
        providers.notify = [this](const QString& title, const QString& body) {
            notices.append(title + u'\n' + body);
        };
        return std::make_unique<SteamInputHelper>(config.get(), providers);
    }

private slots:
    void init()
    {
        dir = std::make_unique<QTemporaryDir>();
        QVERIFY(dir->isValid());
        config = std::make_unique<ConfigManager>(dir->filePath(QStringLiteral("config.json")));
        const QString library = QDir::cleanPath(dir->filePath(QStringLiteral("Library/steamapps")));
        QVERIFY(write(library + QStringLiteral("/appmanifest_4242.acf"),
                      "\"AppState\"\n{\n\t\"appid\"\t\t\"4242\"\n\t\"name\"\t\t\"Fixture Game\"\n"
                      "\t\"installdir\"\t\t\"Fixture Game\"\n}\n"));
        steamExe = library + QStringLiteral("/common/Fixture Game/bin/game.exe");
        otherExe = QDir::cleanPath(dir->filePath(QStringLiteral("Elsewhere/game.exe")));
        QVERIFY(write(steamExe, "MZ"));
        QVERIFY(write(otherExe, "MZ"));
        executable.clear();
        bound.clear();
        opened.clear();
        notices.clear();
    }

    void cleanup()
    {
        config.reset();
        dir.reset();
    }

    void aNonSteamGameIsNeverAdvised()
    {
        auto helper = makeHelper();
        executable = otherExe;
        bound = {ControlId::Capture, ControlId::Guide};
        QSignalSpy changed(helper.get(), &SteamInputHelper::changed);
        helper->refresh();
        QCOMPARE(changed.count(), 1);
        QVERIFY(!helper->steamGame());
        QVERIFY(helper->appId().isEmpty());
        QVERIFY(helper->gameName().isEmpty());
        QVERIFY(helper->boundControls().isEmpty());   // not even asked
        QVERIFY(helper->pendingControls().isEmpty());
        QVERIFY(notices.isEmpty());
        QVERIFY(!helper->openGameLayout());
        QVERIFY(opened.isEmpty());
    }

    void aSteamGameWithBoundButtonsNotifiesOncePerRun()
    {
        auto helper = makeHelper();
        executable = steamExe;
        bound = {ControlId::Capture, ControlId::Guide};
        helper->refresh();
        QVERIFY(helper->steamGame());
        QCOMPARE(helper->appId(), QStringLiteral("4242"));
        QCOMPARE(helper->gameName(), QStringLiteral("Fixture Game"));
        QVERIFY(helper->createShareBound());
        QVERIFY(helper->guideBound());
        QCOMPARE(helper->pendingControls().size(), 2);
        QCOMPARE(notices.size(), 1);
        QVERIFY(notices.constFirst().contains(QStringLiteral("Fixture Game")));
        QVERIFY(notices.constFirst().contains(SteamInputHelper::controlLabel(ControlId::Guide)));
        QVERIFY(notices.constFirst().contains(SteamInputHelper::controlLabel(ControlId::Capture)));
        helper->refresh();
        helper->refresh();
        QCOMPARE(notices.size(), 1);   // same game, same pending set: once per run

        // Nothing bound: nothing to advise, nothing announced.
        bound.clear();
        helper->refresh();
        QVERIFY(helper->pendingControls().isEmpty());
        QCOMPARE(notices.size(), 1);
    }

    void reviewingSilencesUntilTheMappingChanges()
    {
        auto helper = makeHelper();
        executable = steamExe;
        bound = {ControlId::Capture};
        helper->refresh();
        QCOMPARE(helper->pendingControls(), QStringList{ControlId::Capture});
        helper->markReviewed();
        QVERIFY(helper->pendingControls().isEmpty());
        QVERIFY(!config->value(SteamInputHelper::ackKey(QStringLiteral("4242"))).toString().isEmpty());

        // A newly bound advised button is pending (and announced) again.
        bound = {ControlId::Capture, ControlId::Guide};
        helper->refresh();
        QCOMPARE(helper->pendingControls(), QStringList{ControlId::Guide});
        QCOMPARE(notices.size(), 2);

        // The review is stored per game: a new helper (next run) still knows it.
        notices.clear();
        helper->markReviewed();
        auto nextRun = makeHelper();
        nextRun->refresh();
        QVERIFY(nextRun->pendingControls().isEmpty());
        QVERIFY(notices.isEmpty());
    }

    void hidingForTheGameSilencesEveryLaterChange()
    {
        auto helper = makeHelper();
        executable = steamExe;
        bound = {ControlId::Capture};
        helper->refresh();
        helper->hideForGame();
        QCOMPARE(config->value(SteamInputHelper::ackKey(QStringLiteral("4242"))).toString(),
                 QString::fromLatin1(SteamInputAdvice::kDismissedAll));
        bound = {ControlId::Capture, ControlId::Guide};
        helper->refresh();
        QVERIFY(helper->pendingControls().isEmpty());
        QCOMPARE(notices.size(), 1);   // only the one before hiding
        helper->markReviewed();        // cannot downgrade a hide to a review
        QCOMPARE(config->value(SteamInputHelper::ackKey(QStringLiteral("4242"))).toString(),
                 QString::fromLatin1(SteamInputAdvice::kDismissedAll));
    }

    void turningTheHelpOffKeepsAdviceButNeverNotifies()
    {
        config->setValue(ConfigKeys::InputSteamConflictHelp, false);
        auto helper = makeHelper();
        QVERIFY(!helper->enabled());
        executable = steamExe;
        bound = {ControlId::Guide};
        helper->refresh();
        QCOMPARE(helper->pendingControls(), QStringList{ControlId::Guide});
        QVERIFY(notices.isEmpty());
        // Turning it back on re-evaluates through the config signal.
        config->setValue(ConfigKeys::InputSteamConflictHelp, true);
        QVERIFY(helper->enabled());
        QCOMPARE(notices.size(), 1);
    }

    void steamScreensOpenOnlyThroughTheInjectedOpener()
    {
        auto helper = makeHelper();
        QVERIFY(helper->openControllerSettings());
        QCOMPARE(opened, QStringList{SteamInputAdvice::controllerSettingsUrl()});
        QVERIFY(!helper->openGameLayout());   // no Steam game in session yet
        executable = steamExe;
        helper->refresh();
        QVERIFY(helper->openGameLayout());
        QCOMPARE(opened.constLast(), SteamInputAdvice::gameLayoutUrl(QStringLiteral("4242")));
        QVERIFY(opened.constLast().contains(QStringLiteral("4242")));

        SteamInputHelper::Providers none;
        SteamInputHelper silent(config.get(), none);
        QVERIFY(!silent.openControllerSettings());
        silent.refresh();   // no providers at all: nothing to read, nothing to call
        QVERIFY(!silent.steamGame());
    }

    void labelsNameTheTwoAdvisedButtonsDistinctly()
    {
        const QString guide = SteamInputHelper::controlLabel(ControlId::Guide);
        const QString capture = SteamInputHelper::controlLabel(ControlId::Capture);
        QVERIFY(!guide.isEmpty());
        QVERIFY(!capture.isEmpty());
        QVERIFY(guide != capture);
        QCOMPARE(SteamInputHelper::ackKey(QStringLiteral("10")),
                 QString(ConfigKeys::InputSteamConflictAckPrefix) + QStringLiteral("10"));
    }
};

QTEST_GUILESS_MAIN(SteamInputHelperTest)
#include "tst_steaminputhelper.moc"
