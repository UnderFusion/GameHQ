#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>
#include "core/UpdateLayout.h"
#include "core/UpdateMaintenance.h"
#include "updates/UpdateFileWork.h"
#include "updates/UpdatePreflight.h"

class UpdatePreflightTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void acceptsPackagedInstalledAndPortableLayouts_data();
    void acceptsPackagedInstalledAndPortableLayouts();
    void rejectsIncompleteLayoutAndActiveTransaction();
    void retiresOnlyACompletedUpdate_data();
    void retiresOnlyACompletedUpdate();
    void delayedCleanupSharesPreflightWorker_data();
    void delayedCleanupSharesPreflightWorker();
};

void UpdatePreflightTest::acceptsPackagedInstalledAndPortableLayouts_data()
{
    QTest::addColumn<bool>("portable");
    QTest::newRow("installed") << false;
    QTest::newRow("portable") << true;
}

void UpdatePreflightTest::acceptsPackagedInstalledAndPortableLayouts()
{
    QFETCH(bool, portable);
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-preflight-XXXXXX")));
    QVERIFY(dir.isValid());
    QDir().mkpath(QDir(dir.path()).filePath(QStringLiteral("app")));
    auto write = [](const QString &path, const QByteArray &bytes) {
        QFile file(path); return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    QVERIFY(write(QDir(dir.path()).filePath(QStringLiteral("GameHQ.exe")), "launcher"));
    QVERIFY(write(QDir(dir.path()).filePath(QStringLiteral("GameHQUpdater.exe")), "helper"));
    QVERIFY(write(QDir(dir.path()).filePath(QStringLiteral("app/GameHQ.exe")), "app"));
    if (portable)
        QVERIFY(write(QDir(dir.path()).filePath(QStringLiteral("portable.flag")), "choice"));
    QString error;
    QVERIFY2(UpdatePreflight::check(dir.path(), 1024, error), qPrintable(error));
    const QString marker = QDir(dir.path()).filePath(QStringLiteral("portable.flag"));
    QCOMPARE(QFileInfo::exists(marker), portable);
    if (portable) {
        QFile file(marker); QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("choice"));
    }
}

void UpdatePreflightTest::rejectsIncompleteLayoutAndActiveTransaction()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-preflight-reject-XXXXXX")));
    QVERIFY(dir.isValid());
    QString error;
    QVERIFY(!UpdatePreflight::check(dir.path(), 1024, error));
    QVERIFY(error.contains(QStringLiteral("packaged")));
    QDir().mkpath(QDir(dir.path()).filePath(QStringLiteral("app")));
    auto touch = [](const QString &path) { QFile file(path); return file.open(QIODevice::WriteOnly); };
    QVERIFY(touch(QDir(dir.path()).filePath(QStringLiteral("GameHQ.exe"))));
    QVERIFY(touch(QDir(dir.path()).filePath(QStringLiteral("GameHQUpdater.exe"))));
    QVERIFY(touch(QDir(dir.path()).filePath(QStringLiteral("app/GameHQ.exe"))));
    const QDir update(dir.filePath(QStringLiteral(".update")));
    for (const auto& orphan : {QStringLiteral("backup"), QStringLiteral("data-snapshot")}) {
        QVERIFY(update.mkpath(orphan));
        QVERIFY(!UpdatePreflight::check(dir.path(), 1024, error));
        QVERIFY(error.contains(QStringLiteral("previous update")));
        QVERIFY(update.rmdir(orphan));
    }
    QVERIFY(touch(QDir(dir.path()).filePath(QStringLiteral(".update/transaction.phase"))));
    QVERIFY(!UpdatePreflight::check(dir.path(), 1024, error));
    QVERIFY(error.contains(QStringLiteral("previous update")));
}

void UpdatePreflightTest::retiresOnlyACompletedUpdate_data()
{
    QTest::addColumn<QByteArray>("phase");
    QTest::addColumn<bool>("completed");
    QTest::newRow("healthy") << QByteArray("healthy") << true;
    QTest::newRow("rolled-back") << QByteArray("rolled_back") << true;
    // These still need the backup and the data snapshot.
    QTest::newRow("swapped") << QByteArray("swapped") << false;
    QTest::newRow("validating") << QByteArray("validating") << false;
    QTest::newRow("unknown") << QByteArray("something-newer") << false;
}

void UpdatePreflightTest::retiresOnlyACompletedUpdate()
{
    QFETCH(QByteArray, phase);
    QFETCH(bool, completed);
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-preflight-retire-XXXXXX")));
    QVERIFY(dir.isValid());
    const auto write = [&dir](const QString &name, const QByteArray &bytes) {
        QDir().mkpath(QFileInfo(dir.filePath(name)).absolutePath());
        QFile file(dir.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    for (const QString &name : { QStringLiteral("GameHQ.exe"), QStringLiteral("GameHQUpdater.exe"),
                                 QStringLiteral("app/GameHQ.exe") })
        QVERIFY(write(name, "program"));
    const QStringList leftovers = { QStringLiteral(".update/swap.manifest"),
        QStringLiteral(".update/backup/GameHQ.exe"),
        QStringLiteral(".update/data-snapshot/snapshot.manifest") };
    for (const QString &name : leftovers)
        QVERIFY(write(name, "previous"));
    QVERIFY(write(QStringLiteral(".update/transaction.phase"), phase + '\n'));

    UpdatePreflight::retireCompletedUpdate(dir.path());
    QString error;
    QCOMPARE(UpdatePreflight::check(dir.path(), 1024, error), completed);
    for (const QString &name : leftovers)
        QCOMPARE(QFileInfo::exists(dir.filePath(name)), !completed);
}

void UpdatePreflightTest::delayedCleanupSharesPreflightWorker_data()
{
    QTest::addColumn<QString>("first");
    QTest::newRow("download-first") << QStringLiteral("download");
    QTest::newRow("startup-first-cancelled-download") << QStringLiteral("startup");
    QTest::newRow("recheck-incomplete-phase") << QStringLiteral("validating");
}

void UpdatePreflightTest::delayedCleanupSharesPreflightWorker()
{
    QFETCH(QString, first);
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-retire-XXXXXX")));
    QVERIFY(dir.isValid());
    const auto root = dir.path();
    const auto package = std::filesystem::path(root.toStdWString());
    const auto downloads = QString::fromStdWString(update_layout::downloadsDir(package).wstring());
    const auto archive = downloads + QStringLiteral("/package.zip");
    const auto marker = dir.filePath(QStringLiteral(".update/transaction.phase"));
    const auto write = [](const QString &fileName, const QByteArray &data) {
        QFile file(fileName);
        return QDir().mkpath(QFileInfo(fileName).absolutePath())
            && file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    };
    for (const auto &name : {QStringLiteral("GameHQ.exe"), QStringLiteral("app/GameHQ.exe"),
                             QStringLiteral("GameHQUpdater.exe")})
        QVERIFY(write(dir.filePath(name), "fixture"));
    QVERIFY(write(archive, "previous"));
    QVERIFY(write(marker, "healthy\n"));
    for (int i = 0; i < 32; ++i)
        QVERIFY(write(dir.filePath(QStringLiteral(".update/backup/%1").arg(i)), "old"));

    QSemaphore phaseRead, resume;
    bool prepared = false;
    std::atomic_bool cancelledWorkRan{false};
    auto &pool = UpdateFileWork::pool();
    const auto drain = qScopeGuard([&] {
        resume.release();
        pool.waitForDone();
    });
    // Hold the worker immediately after observing the completed phase.
    // The timer is allowed to fire, but cannot retire anything concurrently.
    pool.start([&] {
        const auto previous = maintenance::assessRecovery(package);
        phaseRead.release();
        resume.acquire();
        if (previous.phase != "healthy" || first != QStringLiteral("download"))
            return;
        UpdatePreflight::retireCompletedUpdate(root);
        QString error;
        prepared = UpdatePreflight::check(root, 1024, error) && write(archive, "new");
    });
    QVERIFY(phaseRead.tryAcquire(1, 5000));
    QElapsedTimer clock;
    clock.start();
    UpdatePreflight::queueCompletedCleanup(root);
    const qint64 dispatchUs = clock.nsecsElapsed() / 1000;
    QTimer tick;
    tick.setSingleShot(true);
    QSignalSpy ticked(&tick, &QTimer::timeout);
    tick.start(0);
    QVERIFY(ticked.wait(2000));
    QVERIFY(QFileInfo::exists(archive));
    QVERIFY(QFileInfo::exists(marker));
    if (first == QStringLiteral("validating"))
        QVERIFY(write(marker, "validating\n"));
    if (first == QStringLiteral("startup")) {
        auto cancelled = std::make_shared<std::atomic_bool>(false);
        UpdateFileWork::run(this, cancelled, [&] {
            cancelledWorkRan.store(true);
            return true;
        }, [](bool) { QFAIL("Cancelled preflight continued to download"); });
        cancelled->store(true);
    }
    clock.restart();
    resume.release();
    QVERIFY(pool.waitForDone(10000));
    qInfo() << "Cleanup dispatch (us)" << dispatchUs << "worker completion (ms)" << clock.elapsed();
    QCoreApplication::processEvents();
    QVERIFY(!cancelledWorkRan.load());
    const bool incomplete = first == QStringLiteral("validating");
    QCOMPARE(QFileInfo::exists(marker), incomplete);
    QCOMPARE(QFileInfo::exists(dir.filePath(QStringLiteral(".update/backup/0"))), incomplete);
    if (first == QStringLiteral("startup")) {
        QVERIFY(!QFileInfo::exists(archive));
    } else {
        QCOMPARE(prepared, !incomplete);
        QFile file(archive);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), incomplete ? QByteArray("previous") : QByteArray("new"));
    }
}

QTEST_GUILESS_MAIN(UpdatePreflightTest)
#include "tst_updatepreflight.moc"
