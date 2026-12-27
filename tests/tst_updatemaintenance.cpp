#include <QtTest>

#include "core/UpdateMaintenance.h"
#include "core/UpdateLayout.h"

#include <QTemporaryDir>

#include <fstream>
#include <windows.h>

class UpdateMaintenanceTest : public QObject
{
    Q_OBJECT
private slots:
    void markerLifecycleAndStaleRecovery();
    void clockRollback_data();
    void clockRollback();
    void clockRollbackKeepsRecoveryEvidence();
    void startupRecovery_data();
    void startupRecovery();
    void completedCleanupFailure_data();
    void completedCleanupFailure();
    void refusesIncompleteCleanup();
};

void UpdateMaintenanceTest::markerLifecycleAndStaleRecovery()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path root = dir.path().toStdWString();
    const auto now = std::filesystem::file_time_type::clock::now();
    QCOMPARE(maintenance::inspect(root, false, now).state,
             maintenance::State::Inactive);

    std::string error;
    QVERIFY2(maintenance::begin(root, error), error.c_str());
    QCOMPARE(maintenance::inspect(root, false, now).state,
             maintenance::State::Active);

    const auto marker = root / L".update" / L"maintenance.lock";
    std::filesystem::last_write_time(marker, now - std::chrono::minutes(6));
    QCOMPARE(maintenance::inspect(root, true, now).state,
             maintenance::State::Active);
    QCOMPARE(maintenance::inspect(root, false, now).state,
             maintenance::State::StaleRecovery);

    std::ofstream(root / L".update" / L"transaction.phase") << "healthy\n";
    QCOMPARE(maintenance::inspect(root, true, now).state,
             maintenance::State::Active);
    QCOMPARE(maintenance::inspect(root, false, now).state,
             maintenance::State::Inactive);
    maintenance::finish(root);
    QVERIFY(!std::filesystem::exists(marker));
}

// The marker's timestamp comes from the clock at hand-off; the reader's clock
// may since have been moved back (time sync, DST repair, a manual change).
void UpdateMaintenanceTest::clockRollback_data()
{
    QTest::addColumn<int>("markerAheadSeconds");
    QTest::addColumn<bool>("helperActive");
    QTest::addColumn<QByteArray>("phase");
    QTest::addColumn<int>("expected");
    const int active = int(maintenance::State::Active);
    const int stale = int(maintenance::State::StaleRecovery);
    const int inactive = int(maintenance::State::Inactive);
    // Small skew: a fresh marker must keep excluding ordinary starts.
    QTest::newRow("ahead-1s") << 1 << false << QByteArray() << active;
    QTest::newRow("ahead-5min-boundary") << 300 << false << QByteArray() << active;
    // Beyond the stale window the age is unknowable: never wait for the clock.
    QTest::newRow("ahead-5min-1s") << 301 << false << QByteArray() << stale;
    QTest::newRow("ahead-1day") << 86400 << false << QByteArray() << stale;
    QTest::newRow("ahead-10years") << 315360000 << false << QByteArray() << stale;
    QTest::newRow("ahead-1day-swapped") << 86400 << false << QByteArray("swapped") << stale;
    QTest::newRow("ahead-1day-unknown-phase") << 86400 << false << QByteArray("garbage") << stale;
    // A live helper always wins, whatever the timestamp says.
    QTest::newRow("helper-ahead-1day") << 86400 << true << QByteArray() << active;
    QTest::newRow("helper-ahead-1day-swapped") << 86400 << true << QByteArray("swapped") << active;
    QTest::newRow("helper-ahead-1day-healthy") << 86400 << true << QByteArray("healthy") << active;
    // A finished transaction never blocks, as before.
    QTest::newRow("ahead-1day-healthy") << 86400 << false << QByteArray("healthy") << inactive;
    QTest::newRow("ahead-1s-rolled-back") << 1 << false << QByteArray("rolled_back") << inactive;
}

void UpdateMaintenanceTest::clockRollback()
{
    QFETCH(int, markerAheadSeconds);
    QFETCH(bool, helperActive);
    QFETCH(QByteArray, phase);
    QFETCH(int, expected);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path root = dir.path().toStdWString();
    std::string error;
    QVERIFY2(maintenance::begin(root, error), error.c_str());
    if (!phase.isEmpty())
        std::ofstream(root / L".update" / L"transaction.phase", std::ios::binary)
            << phase.constData() << '\n';
    const auto marker = root / L".update" / L"maintenance.lock";
    const auto now = std::filesystem::file_time_type::clock::now();
    std::filesystem::last_write_time(marker, now + std::chrono::seconds(markerAheadSeconds));
    // Repeated starts give the same answer: nothing is consumed by asking.
    for (int attempt = 0; attempt < 3; ++attempt)
        QCOMPARE(int(maintenance::inspect(root, helperActive, now).state), expected);
    QVERIFY(std::filesystem::exists(marker));
}

// Releasing the start block must not weaken recovery: the interrupted
// transaction is still reported, and every rollback artifact is untouched.
void UpdateMaintenanceTest::clockRollbackKeepsRecoveryEvidence()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path root = dir.path().toStdWString();
    const auto update = root / L".update";
    std::string error;
    QVERIFY2(maintenance::begin(root, error), error.c_str());
    std::filesystem::create_directories(update / L"backup");
    std::ofstream(update / L"backup" / L"sentinel") << "rollback data";
    std::ofstream(update / L"swap.manifest") << "journal";
    std::ofstream(update / L"transaction.json") << "{}";
    std::ofstream(update / L"transaction.phase") << "swapped\n";
    const auto marker = update / L"maintenance.lock";
    const auto now = std::filesystem::file_time_type::clock::now();
    std::filesystem::last_write_time(marker, now + std::chrono::hours(24));

    const maintenance::Info info = maintenance::inspect(root, false, now);
    QCOMPARE(info.state, maintenance::State::StaleRecovery);
    QCOMPARE(info.phase, std::string("swapped"));
    QVERIFY(maintenance::recoveryRequired(root));
    QVERIFY(!maintenance::cleanupCompleted(root, error));
    for (const wchar_t *name : {L"maintenance.lock", L"swap.manifest", L"transaction.json",
                                 L"transaction.phase"})
        QVERIFY(std::filesystem::exists(update / name));
    QVERIFY(std::filesystem::exists(update / L"backup" / L"sentinel"));
}

void UpdateMaintenanceTest::startupRecovery_data()
{
    QTest::addColumn<QByteArray>("phase");
    QTest::addColumn<bool>("journal");
    QTest::addColumn<bool>("expected");
    QTest::newRow("clean-install") << QByteArray() << false << false;
    QTest::newRow("orphan-journal") << QByteArray() << true << true;
    for (const QByteArray phase : {QByteArray("healthy"), QByteArray("rolled_back")}) {
        QTest::newRow((phase + "-journal").constData()) << phase << true << false;
        QTest::newRow((phase + "-no-journal").constData()) << phase << false << false;
    }
    for (const QByteArray phase : {QByteArray("staged"), QByteArray("data_snapshotted"),
                                   QByteArray("swapped"), QByteArray("validating"),
                                   QByteArray("unknown")}) {
        QTest::newRow((phase + "-journal").constData()) << phase << true << true;
        QTest::newRow((phase + "-no-journal").constData()) << phase << false << true;
    }
}

void UpdateMaintenanceTest::startupRecovery()
{
    QFETCH(QByteArray, phase);
    QFETCH(bool, journal);
    QFETCH(bool, expected);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path root = dir.path().toStdWString();
    std::filesystem::create_directories(root / L".update");
    if (!phase.isEmpty())
        std::ofstream(root / L".update" / L"transaction.phase", std::ios::binary)
            << phase.constData() << "\r\n";
    if (journal)
        std::ofstream(root / L".update" / L"swap.manifest") << "retained journal\n";
    QCOMPARE(maintenance::recoveryRequired(root), expected);
    // Deciding to start must leave rollback evidence untouched.
    QCOMPARE(std::filesystem::exists(root / L".update" / L"swap.manifest"), journal);
}

void UpdateMaintenanceTest::completedCleanupFailure_data()
{
    QTest::addColumn<QString>("lockedRelative");
    QTest::addColumn<QByteArray>("phase");
    for (const QByteArray phase : {QByteArray("healthy"), QByteArray("rolled_back")}) {
        for (const QString relative : {QStringLiteral("backup/sentinel"),
                                        QStringLiteral("downloads/sentinel"),
                                        QStringLiteral("swap.manifest"),
                                        QStringLiteral("healthy.token"),
                                        QStringLiteral("transaction.json"),
                                        QStringLiteral("transaction.phase")}) {
            QTest::newRow((phase + '-' + relative.toUtf8()).constData()) << relative << phase;
        }
    }
}

void UpdateMaintenanceTest::completedCleanupFailure()
{
    QFETCH(QString, lockedRelative);
    QFETCH(QByteArray, phase);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path root = dir.path().toStdWString();
    const auto update = root / L".update";
    for (const wchar_t *name : {L"backup", L"data-snapshot", L"staging", L"failed-new", L"downloads"}) {
        std::filesystem::create_directories(update / name);
        std::ofstream(update / name / L"sentinel") << "diagnostic data";
    }
    for (const wchar_t *name : {L"swap.manifest", L"healthy.token", L"transaction.json", L"updater.log"})
        std::ofstream(update / name) << "diagnostic evidence";
    std::ofstream(update / L"transaction.phase") << phase.constData() << '\n';
    const auto lockedPath = update / lockedRelative.toStdWString();
    HANDLE locked = CreateFileW(lockedPath.c_str(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    QVERIFY(locked != INVALID_HANDLE_VALUE);
    std::string error;
    const bool cleaned = maintenance::cleanupCompleted(root, error);
    CloseHandle(locked);
    QVERIFY(!cleaned);
    QVERIFY(!error.empty());
    QVERIFY(std::filesystem::exists(update / L"transaction.phase"));
    QVERIFY(std::filesystem::exists(lockedPath));
    // The next ordinary startup remains possible after any partial failure.
    QVERIFY(!maintenance::recoveryRequired(root));
    QVERIFY2(maintenance::cleanupCompleted(root, error), error.c_str());
    QVERIFY(!std::filesystem::exists(update / L"transaction.phase"));
    QVERIFY(!std::filesystem::exists(update / L"swap.manifest"));
    QVERIFY(!std::filesystem::exists(update / L"backup"));
    QVERIFY(std::filesystem::exists(update / L"updater.log"));
    QVERIFY(!maintenance::recoveryRequired(root));
    // A second caller may remember the old terminal phase. Cleanup must
    // re-read it before removing a download from a later attempt.
    const auto downloads = update_layout::downloadsDir(root);
    std::filesystem::create_directories(downloads);
    std::ofstream(downloads / L"new.zip") << "later attempt";
    QVERIFY(!maintenance::cleanupCompleted(root, error));
    QVERIFY(std::filesystem::exists(downloads / L"new.zip"));
}

void UpdateMaintenanceTest::refusesIncompleteCleanup()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path root = dir.path().toStdWString();
    const auto update = root / L".update";
    std::filesystem::create_directories(update / L"backup");
    std::ofstream(update / L"transaction.phase") << "validating\n";
    std::ofstream(update / L"swap.manifest") << "journal";
    std::ofstream(update / L"backup" / L"sentinel") << "rollback data";
    std::string error;
    QVERIFY(!maintenance::cleanupCompleted(root, error));
    QVERIFY(std::filesystem::exists(update / L"backup" / L"sentinel"));
    QVERIFY(maintenance::recoveryRequired(root));
}

QTEST_APPLESS_MAIN(UpdateMaintenanceTest)
#include "tst_updatemaintenance.moc"
