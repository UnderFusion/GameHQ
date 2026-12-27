// aud3-b3: SettingsRouter's outcomes for the keys it special-cases.
//
// The capture roots are delegated to the real CaptureLocations against a
// temporary config and folders. The startup toggle is deliberately NOT driven
// here: it writes the Windows Run key of the signed-in user, which a test on
// the owner's machine must never touch (tst_startupmanager covers that logic).
// The router is built without a StartupManager, which also proves that no
// other key ever reaches it.
#include "ui/SettingsRouter.h"

#include "config/CaptureLocations.h"
#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

class SettingsRouterTest : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> dir;
    std::unique_ptr<ConfigManager> config;
    std::unique_ptr<CaptureLocations> locations;
    std::unique_ptr<SettingsRouter> router;

    QString folder(const QString& name) const { return QDir::cleanPath(dir->filePath(name)); }

    static bool sameFolder(const QString& a, const QString& b)
    {
        return QDir::cleanPath(QFileInfo(a).absoluteFilePath())
                   .compare(QDir::cleanPath(QFileInfo(b).absoluteFilePath()), Qt::CaseInsensitive) == 0;
    }

private slots:
    void init()
    {
        dir = std::make_unique<QTemporaryDir>();
        QVERIFY(dir->isValid());
        config = std::make_unique<ConfigManager>(dir->filePath(QStringLiteral("config.json")));
        locations = std::make_unique<CaptureLocations>(config.get());
        router = std::make_unique<SettingsRouter>(nullptr, locations.get());
    }

    void cleanup()
    {
        router.reset();
        locations.reset();
        config.reset();
        dir.reset();
    }

    void ordinaryKeysArePlainAndTouchNothing()
    {
        for (const QString& key : {QString(ConfigKeys::CaptureMode), QString(ConfigKeys::ReplayAuto),
                                   QStringLiteral("not.a.real.key")}) {
            QCOMPARE(router->change(key, QStringLiteral("x")), SettingsRouter::Outcome::Plain);
            QCOMPARE(router->reset(key), SettingsRouter::Outcome::Plain);
        }
        QVERIFY(config->isDefault(ConfigKeys::StorageScreenshotsRoot));
        QVERIFY(config->isDefault(ConfigKeys::StorageClipsRoot));
    }

    // What Settings reports about the folders.
    void aCaptureRootIsUsableWhenItCanBeWrittenOrCreated()
    {
        QVERIFY(CaptureLocations::isUsable(dir->path()));
        // Created with the next capture.
        QVERIFY(CaptureLocations::isUsable(folder(QStringLiteral("not/yet/there"))));
        QFile file(folder(QStringLiteral("file")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(!CaptureLocations::isUsable(file.fileName()));
        QVERIFY(!CaptureLocations::isUsable(file.fileName() + QStringLiteral("/below")));
        // An unplugged drive.
        for (char letter = 'Z'; letter > 'C'; --letter) {
            const QString drive = QLatin1Char(letter) + QStringLiteral(":/");
            if (QFileInfo::exists(drive))
                continue;
            QVERIFY(!CaptureLocations::isUsable(drive + QStringLiteral("Captures/GameHQ")));
            return;
        }
        QSKIP("Every drive letter is in use");
    }

    void aNewCaptureRootIsConsumedAndRequestsARescan_data()
    {
        QTest::addColumn<QString>("key");
        QTest::addColumn<bool>("screenshots");
        QTest::newRow("screenshots") << QString(ConfigKeys::StorageScreenshotsRoot) << true;
        QTest::newRow("clips") << QString(ConfigKeys::StorageClipsRoot) << false;
    }

    void aNewCaptureRootIsConsumedAndRequestsARescan()
    {
        QFETCH(QString, key);
        QFETCH(bool, screenshots);
        const QString target = folder(QStringLiteral("New Root/Nested"));
        QVERIFY(!QFileInfo::exists(target));
        QCOMPARE(router->change(key, target), SettingsRouter::Outcome::Rescan);
        QVERIFY(QFileInfo(target).isDir());   // created by the delegate
        const QString root = screenshots ? locations->screenshotsBaseRoot() : locations->clipsBaseRoot();
        QVERIFY2(sameFolder(root, target), qPrintable(root));
        QVERIFY(!config->isDefault(key));     // the delegate persisted it itself
        // Only the key that changed moved.
        const QString other = screenshots ? QString(ConfigKeys::StorageClipsRoot)
                                          : QString(ConfigKeys::StorageScreenshotsRoot);
        QVERIFY(config->isDefault(other));

        // Resetting a moved root goes back to the default and rescans too.
        QCOMPARE(router->reset(key), SettingsRouter::Outcome::Rescan);
        QVERIFY(config->isDefault(key));
    }

    void anInvalidCaptureRootIsConsumedWithoutAWrite()
    {
        const QString before = locations->screenshotsBaseRoot();
        // (A relative path such as "." is not invalid: it resolves against the
        // package root in portable mode.)
        for (const QString& bad : {QString(), QStringLiteral("   ")}) {
            QCOMPARE(router->change(ConfigKeys::StorageScreenshotsRoot, bad),
                     SettingsRouter::Outcome::Consumed);
            QVERIFY(config->isDefault(ConfigKeys::StorageScreenshotsRoot));
            QCOMPARE(locations->screenshotsBaseRoot(), before);
        }
        // A path below an existing file cannot be created.
        const QString file = folder(QStringLiteral("plain-file"));
        {
            QFile out(file);
            QVERIFY(out.open(QIODevice::WriteOnly));
        }
        QCOMPARE(router->change(ConfigKeys::StorageClipsRoot, file + QStringLiteral("/below")),
                 SettingsRouter::Outcome::Consumed);
        QVERIFY(config->isDefault(ConfigKeys::StorageClipsRoot));
    }
};

QTEST_GUILESS_MAIN(SettingsRouterTest)
#include "tst_settingsrouter.moc"
