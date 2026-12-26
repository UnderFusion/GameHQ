#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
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

QTEST_GUILESS_MAIN(UpdatePreflightTest)
#include "tst_updatepreflight.moc"
