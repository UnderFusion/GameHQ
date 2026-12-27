#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include "TestReleaseSigner.h"
#include <QProcess>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>
#include <QUuid>
#include <miniz.h>
#include "updater/UpdaterTransaction.h"
#include "updater/UpdaterDataSnapshot.h"
#include "updater/UpdaterSwap.h"
#include "updater/UpdaterHealth.h"
#include "updater/UpdaterRecovery.h"
#include "launcher/UpdaterPromotion.h"
#include "core/UpdateMaintenance.h"
#include "core/UpdaterHandshake.h"
#include "core/PathContainment.h"
#include <windows.h>
#include <fstream>

// The token is written just before exit. Windows may still lock the copied
// executable when QTemporaryDir tries to remove the test installation.
static bool removeRestartedFixture(const QDir& root)
{
    const QString path = root.filePath(QStringLiteral("GameHQ.exe"));
    return QTest::qWaitFor([&path] { return QFile::remove(path) || !QFile::exists(path); }, 10000);
}

class UpdaterTransactionTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void dryRunListsOperationsWithoutWriting();
    void rejectsPathOutsidePackageRoot();
    void stagesValidPackage();
    void rejectsTraversalAndRemovesStaging();
    void rejectsForbiddenDataAndBadManifest();
    void rejectsPackageChangedAfterVerification();
    void snapshotsAndRestoresDataWithoutTouchingCaptures();
    void restoresARealSqliteDatabaseAfterFailedMigration();
    void failedSnapshotLeavesLiveDataAlone();
    void restoreIgnoresTheJournalOfAKilledMigration();
    void failedRestoreKeepsUntouchedDataFiles();
    void swapsOnlyOwnedProgramFiles();
    void lockedFileAbortsAndRollsBack();
    void healthyStartPublishesToken();
    void missingHealthTokenTimesOut();
    void exitedApplicationFailsWithoutWaitingOutTheDeadline();
    void recoveryKeepsAnUpdateThatAlreadyReportedHealth();
    void withinRootHelperRejectsEscapes();
    void rejectsReservedWindowsNames();
    void stagingHoldsTheVerifiedPackageAgainstWriters();
    void refusesOlderVersionAndForeignDataDir();
    void failedHealthRollbackRestoresProgramAndData();
    void interruptedMixedSwapRecoversPreviousProgram();
    void clockRollbackLaunchRecoversMixedInstall();
    void recoversWithoutTheDownloadedPackage();
    void confirmsHealthWithoutTheDownloadedPackage();
    void restoreModesStillRefuseForeignPaths();
    void uncertainRecoveryPreservesEvidence();
    void validatingWithoutRollbackCanOnlyConfirmHealth();
    void rejectsPackageRequiringNewerUpdater();
    void promotesOnlySelfTestingPendingHelper();
    void completeApplyCleansStaleStagingAndPreservesUserData();
    void handoffRequiresCallerCommit_data();
    void handoffRequiresCallerCommit();
    void bindsHandoffToTheExactAuthorisingProcess();
    void shippedHelperRefusesTestTrustMaterial();
    void rejectsReleaseSignedForNewerUpdater();
    void refusesRetiredStepModes_data();
    void refusesRetiredStepModes();
    void keepsPendingHelperWhenItsLaunchIsBlocked();

private:
    static QString writeFixture(const QString &root, const QString &backupDir,
                                qint64 callerPid = QCoreApplication::applicationPid());
    // Re-signs the staged package so the transaction still carries evidence a
    // real release manifest would have produced.
    // The signed minimum defaults far below the helper under test.
    static bool refreshEvidence(const QString &packagePath, QJsonObject &object,
                                const QString &minimumUpdaterVersion = QStringLiteral("0.0.1"));
    static bool writeZip(const QString &path, const QList<QPair<QByteArray, QByteArray>> &entries);
    static bool stageHealthyRelease(const QString &transactionPath);
    static bool syncTransactionHash(const QString &transaction, const QString &package,
                                    const QString &minimumUpdaterVersion = QStringLiteral("0.0.1"));
    static QProcess *runHelper(const QString &mode, const QString &transaction, QObject *parent);
};

namespace
{
// The helper now pins its wait to one exact process, so fixtures must carry a
// creation time that really belongs to the process id they name.
quint64 processCreationTime(qint64 pid)
{
    FILETIME created{};
    FILETIME exited{};
    FILETIME kernel{};
    FILETIME user{};
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!process)
        return 0;
    const bool ok = GetProcessTimes(process, &created, &exited, &kernel, &user);
    CloseHandle(process);
    if (!ok)
        return 0;
    return (static_cast<quint64>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}
} // namespace

QString UpdaterTransactionTest::writeFixture(const QString &root, const QString &backupDir,
                                             qint64 callerPid)
{
    const QString updateDir = QDir(root).filePath(QStringLiteral(".update"));
    const QString downloadsDir = QDir(updateDir).filePath(QStringLiteral("downloads"));
    QDir().mkpath(downloadsDir);
    QDir().mkpath(QDir(root).filePath(QStringLiteral("gamehq-data")));
    const QString packagePath = QDir(downloadsDir).filePath(
        QStringLiteral("GameHQ-9.8.7-win64-update.zip"));
    QFile package(packagePath);
    if (!package.open(QIODevice::WriteOnly) || package.write("verified package") != 16)
        return {};
    package.close();

    QJsonObject object {
        { QStringLiteral("schemaVersion"), 2 },
        { QStringLiteral("productId"), QStringLiteral("underfusion.gamehq") },
        { QStringLiteral("expectedVersion"), QStringLiteral("9.8.7") },
        { QStringLiteral("packageRoot"), QDir::toNativeSeparators(root) },
        { QStringLiteral("packagePath"), QDir::toNativeSeparators(packagePath) },
        { QStringLiteral("stagingDir"), QDir::toNativeSeparators(QDir(updateDir).filePath(QStringLiteral("staging"))) },
        { QStringLiteral("backupDir"), QDir::toNativeSeparators(backupDir) },
        { QStringLiteral("restartExecutable"), QDir::toNativeSeparators(QDir(root).filePath(QStringLiteral("GameHQ.exe"))) },
        { QStringLiteral("healthTokenPath"), QDir::toNativeSeparators(QDir(updateDir).filePath(QStringLiteral("healthy.token"))) },
        { QStringLiteral("dataDir"), QDir::toNativeSeparators(QDir(root).filePath(QStringLiteral("gamehq-data"))) },
        { QStringLiteral("dataSnapshotDir"), QDir::toNativeSeparators(QDir(updateDir).filePath(QStringLiteral("data-snapshot"))) },
        { QStringLiteral("callerPid"), callerPid },
        { QStringLiteral("callerCreationTime"), static_cast<qint64>(processCreationTime(callerPid)) },
        { QStringLiteral("phase"), QStringLiteral("download_verified") }
    };
    if (!refreshEvidence(packagePath, object))
        return {};
    const QString transactionPath = QDir(updateDir).filePath(QStringLiteral("transaction.json"));
    QFile transaction(transactionPath);
    if (!transaction.open(QIODevice::WriteOnly)
        || transaction.write(QJsonDocument(object).toJson(QJsonDocument::Compact)) <= 0)
        return {};
    return transactionPath;
}

bool UpdaterTransactionTest::writeZip(
    const QString &path, const QList<QPair<QByteArray, QByteArray>> &entries)
{
    mz_zip_archive zip{};
    const QByteArray nativePath = QFile::encodeName(path);
    if (!mz_zip_writer_init_file(&zip, nativePath.constData(), 0))
        return false;
    bool ok = true;
    for (const auto &entry : entries) {
        if (!mz_zip_writer_add_mem(&zip, entry.first.constData(), entry.second.constData(),
                                   static_cast<size_t>(entry.second.size()), MZ_BEST_SPEED)) {
            ok = false;
            break;
        }
    }
    if (ok)
        ok = mz_zip_writer_finalize_archive(&zip);
    mz_zip_writer_end(&zip);
    return ok;
}

QProcess *UpdaterTransactionTest::runHelper(const QString &mode, const QString &transaction,
                                            QObject *parent)
{
    auto *process = new QProcess(parent);
    process->start(QStringLiteral(UPDATER_EXE), { mode, transaction });
    return process;
}

bool UpdaterTransactionTest::refreshEvidence(const QString &packagePath, QJsonObject &object,
                                             const QString &minimumUpdaterVersion)
{
    QFile packageFile(packagePath);
    if (!packageFile.open(QIODevice::ReadOnly))
        return false;
    const QByteArray bytes = packageFile.readAll();
    packageFile.close();
    const QString packageHash = QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    const QString version = object.value(QStringLiteral("expectedVersion")).toString();
    const QString assetName = QFileInfo(packagePath).fileName();
    const auto manifest = test_release_signer::buildManifest(
        version.toStdString(), 3,
        {{"update", assetName.toStdString(), static_cast<std::uint64_t>(bytes.size()),
          packageHash.toStdString()}},
        test_release_signer::kTestKeyId, "underfusion.gamehq", minimumUpdaterVersion.toStdString());
    const QByteArray manifestBytes(reinterpret_cast<const char *>(manifest.data()),
                                   static_cast<qsizetype>(manifest.size()));
    const QString signature = QString::fromStdString(test_release_signer::sign(manifest));

    const QString downloads = QFileInfo(packagePath).absolutePath();
    const QString manifestPath = QDir(downloads).filePath(QStringLiteral("gamehq-release.json"));
    const QString signaturePath = QDir(downloads).filePath(QStringLiteral("gamehq-release.sig"));
    QFile manifestFile(manifestPath);
    if (!manifestFile.open(QIODevice::WriteOnly | QIODevice::Truncate)
        || manifestFile.write(manifestBytes) != manifestBytes.size())
        return false;
    manifestFile.close();
    QFile signatureFile(signaturePath);
    const QByteArray signatureBytes = signature.toLatin1() + QByteArrayLiteral("\n");
    if (!signatureFile.open(QIODevice::WriteOnly | QIODevice::Truncate)
        || signatureFile.write(signatureBytes) != signatureBytes.size())
        return false;
    signatureFile.close();

    object.insert(QStringLiteral("expectedSha256"), packageHash);
    object.insert(QStringLiteral("manifestPath"), QDir::toNativeSeparators(manifestPath));
    object.insert(QStringLiteral("signaturePath"), QDir::toNativeSeparators(signaturePath));
    object.insert(QStringLiteral("manifestSha256"), QString::fromLatin1(
        QCryptographicHash::hash(manifestBytes, QCryptographicHash::Sha256).toHex()));
    object.insert(QStringLiteral("releaseSignature"), signature);
    object.insert(QStringLiteral("releaseKeyId"),
                  QString::fromLatin1(test_release_signer::kTestKeyId));
    object.insert(QStringLiteral("releaseSequence"), 3);
    object.insert(QStringLiteral("artifactName"), assetName);
    object.insert(QStringLiteral("artifactSize"), static_cast<qint64>(bytes.size()));
    object.insert(QStringLiteral("artifactSha256"), packageHash);
    return true;
}

bool UpdaterTransactionTest::syncTransactionHash(const QString &transaction, const QString &package,
                                                 const QString &minimumUpdaterVersion)
{
    QFile transactionFile(transaction);
    if (!transactionFile.open(QIODevice::ReadOnly))
        return false;
    QJsonObject object = QJsonDocument::fromJson(transactionFile.readAll()).object();
    transactionFile.close();
    if (!refreshEvidence(package, object, minimumUpdaterVersion))
        return false;
    if (!transactionFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return transactionFile.write(QJsonDocument(object).toJson(QJsonDocument::Compact)) > 0;
}

void UpdaterTransactionTest::dryRunListsOperationsWithoutWriting()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-dryrun-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString staging = QDir(dir.path()).filePath(QStringLiteral(".update/staging"));
    const QString backup = QDir(dir.path()).filePath(QStringLiteral(".update/backup"));
    const QString transaction = writeFixture(dir.path(), backup);
    QVERIFY(!transaction.isEmpty());
    QVERIFY(!QFileInfo::exists(staging));
    QVERIFY(!QFileInfo::exists(backup));

    QProcess process;
    process.start(QStringLiteral(UPDATER_EXE), { QStringLiteral("--dry-run"), transaction });
    QVERIFY(process.waitForFinished(10000));
    QCOMPARE(process.exitCode(), 0);
    const QByteArray output = process.readAllStandardOutput();
    QVERIFY(output.contains("DRY RUN - no files will be changed"));
    QVERIFY(output.contains("BACKUP IF PRESENT GameHQ.exe"));
    QVERIFY(output.contains("INSTALL IF PRESENT app/"));
    QVERIFY(output.contains("INSTALL IF PRESENT licenses/"));
    QVERIFY(output.contains("--post-update 9.8.7"));
    QVERIFY2(process.readAllStandardError().isEmpty(), process.readAllStandardError().constData());
    QVERIFY(!QFileInfo::exists(staging));
    QVERIFY(!QFileInfo::exists(backup));
}

void UpdaterTransactionTest::rejectsPathOutsidePackageRoot()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-escape-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString escaped = QDir(dir.path()).absoluteFilePath(QStringLiteral("../escaped-backup"));
    const QString transaction = writeFixture(dir.path(), escaped);
    QVERIFY(!transaction.isEmpty());

    QProcess process;
    process.start(QStringLiteral(UPDATER_EXE), { QStringLiteral("--dry-run"), transaction });
    QVERIFY(process.waitForFinished(10000));
    QVERIFY(process.exitCode() != 0);
    QVERIFY(process.readAllStandardError().contains("escapes the package root"));
    QVERIFY(!QFileInfo::exists(escaped));
}

void UpdaterTransactionTest::stagesValidPackage()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-stage-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString transaction = writeFixture(
        dir.path(), QDir(dir.path()).filePath(QStringLiteral(".update/backup")));
    QVERIFY(!transaction.isEmpty());
    const QString package = QDir(dir.path()).filePath(
        QStringLiteral(".update/downloads/GameHQ-9.8.7-win64-update.zip"));
    const QByteArray manifest = R"({"schemaVersion":1,"productId":"underfusion.gamehq","appVersion":"9.8.7","layoutVersion":1,"minimumUpdaterVersion":"0.6.10"})";
    QVERIFY(writeZip(package, {{"GameHQ.exe", "launcher"}, {"app/GameHQ.exe", "application"},
                               {"update-package.json", manifest}, {"README.txt", "readme"},
                               {"licenses/SOURCE_OFFER.txt", "source binding"}}));
    QVERIFY(syncTransactionHash(transaction, package));

    QScopedPointer<QProcess> process(runHelper(QStringLiteral("--stage"), transaction, this));
    QVERIFY(process->waitForFinished(10000));
    QCOMPARE(process->exitCode(), 0);
    QVERIFY(process->readAllStandardOutput().contains("STAGED AND VALIDATED"));
    QVERIFY(QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral(".update/staging/app/GameHQ.exe"))));
    QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral("app/GameHQ.exe"))));
}

void UpdaterTransactionTest::rejectsTraversalAndRemovesStaging()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-traversal-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString transaction = writeFixture(
        dir.path(), QDir(dir.path()).filePath(QStringLiteral(".update/backup")));
    const QString package = QDir(dir.path()).filePath(
        QStringLiteral(".update/downloads/GameHQ-9.8.7-win64-update.zip"));
    QVERIFY(writeZip(package, {{"../escaped.txt", "hostile"}}));
    QVERIFY(syncTransactionHash(transaction, package));

    QScopedPointer<QProcess> process(runHelper(QStringLiteral("--stage"), transaction, this));
    QVERIFY(process->waitForFinished(10000));
    QVERIFY(process->exitCode() != 0);
    QVERIFY(process->readAllStandardError().contains("traversal"));
    QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral("escaped.txt"))));
    QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral(".update/staging"))));
}

void UpdaterTransactionTest::rejectsForbiddenDataAndBadManifest()
{
    const QList<QPair<QByteArray, QByteArray>> badEntries[] = {
        {{"GameHQ.exe", "launcher"}, {"app/GameHQ.exe", "application"},
         {"portable.flag", "1"}, {"update-package.json", "{}"}},
        {{"GameHQ.exe", "launcher"}, {"app/GameHQ.exe", "application"},
         {"update-package.json", R"({"schemaVersion":1,"productId":"underfusion.gamehq","appVersion":"9.8.6","layoutVersion":1,"minimumUpdaterVersion":"0.6.10"})"}}
    };
    for (const auto &entries : badEntries) {
        QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-invalid-XXXXXX")));
        QVERIFY(dir.isValid());
        const QString transaction = writeFixture(
            dir.path(), QDir(dir.path()).filePath(QStringLiteral(".update/backup")));
        const QString package = QDir(dir.path()).filePath(
            QStringLiteral(".update/downloads/GameHQ-9.8.7-win64-update.zip"));
        QVERIFY(writeZip(package, entries));
        QVERIFY(syncTransactionHash(transaction, package));
        QScopedPointer<QProcess> process(runHelper(QStringLiteral("--stage"), transaction, this));
        QVERIFY(process->waitForFinished(10000));
        QVERIFY(process->exitCode() != 0);
        QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral(".update/staging"))));
        QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral("app/GameHQ.exe"))));
    }
}

void UpdaterTransactionTest::rejectsPackageChangedAfterVerification()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-hash-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString transaction = writeFixture(
        dir.path(), QDir(dir.path()).filePath(QStringLiteral(".update/backup")));
    const QString package = QDir(dir.path()).filePath(
        QStringLiteral(".update/downloads/GameHQ-9.8.7-win64-update.zip"));
    const QByteArray manifest = R"({"schemaVersion":1,"productId":"underfusion.gamehq","appVersion":"9.8.7","layoutVersion":1,"minimumUpdaterVersion":"0.6.10"})";
    QVERIFY(writeZip(package, {{"GameHQ.exe", "launcher"}, {"app/GameHQ.exe", "application"},
                               {"update-package.json", manifest}}));
    // Deliberately keep the transaction's hash of the earlier placeholder. The
    // signed manifest now catches the swap before staging even begins, because
    // the replacement has a different length than the authorised artifact.
    QScopedPointer<QProcess> process(runHelper(QStringLiteral("--stage"), transaction, this));
    QVERIFY(process->waitForFinished(10000));
    QVERIFY(process->exitCode() != 0);
    QVERIFY(process->readAllStandardError().contains("signed manifest"));
    QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral(".update/staging"))));

    // A same-length swap passes the manifest length check and must still be
    // stopped by the package hash comparison during staging.
    QFile staged(package);
    QVERIFY(staged.open(QIODevice::ReadOnly));
    const qint64 authorisedSize = staged.size();
    staged.close();
    QVERIFY(syncTransactionHash(transaction, package));
    QVERIFY(staged.open(QIODevice::ReadWrite));
    QVERIFY(staged.seek(authorisedSize - 1));
    QVERIFY(staged.write(QByteArrayLiteral("!")) == 1);
    staged.close();
    QCOMPARE(QFileInfo(package).size(), authorisedSize);
    QScopedPointer<QProcess> sameLength(runHelper(QStringLiteral("--stage"), transaction, this));
    QVERIFY(sameLength->waitForFinished(10000));
    QVERIFY(sameLength->exitCode() != 0);
    QVERIFY(sameLength->readAllStandardError().contains("SHA-256 changed"));
    QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral(".update/staging"))));
}

void UpdaterTransactionTest::snapshotsAndRestoresDataWithoutTouchingCaptures()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-data-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString data = QDir(dir.path()).filePath(QStringLiteral("gamehq-data"));
    const QString captures = QDir(dir.path()).filePath(QStringLiteral("Captures"));
    const QString snapshot = QDir(dir.path()).filePath(QStringLiteral(".update/data-snapshot"));
    QDir().mkpath(data);
    QDir().mkpath(captures);
    auto write = [](const QString &path, const QByteArray &contents) {
        QFile file(path); return file.open(QIODevice::WriteOnly | QIODevice::Truncate)
            && file.write(contents) == contents.size();
    };
    QVERIFY(write(QDir(data).filePath(QStringLiteral("config.json")), "old config"));
    QVERIFY(write(QDir(data).filePath(QStringLiteral("gamehq.db")), "old database"));
    QVERIFY(write(QDir(data).filePath(QStringLiteral("gamehq.db-wal")), "old wal"));
    QVERIFY(write(QDir(data).filePath(QStringLiteral("gamehq.db-journal")), "old journal"));
    const QString capture = QDir(captures).filePath(QStringLiteral("clip.mp4"));
    QVERIFY(write(capture, "user media"));
    std::string error;
    QVERIFY2(maintenance::begin(dir.path().toStdWString(), error), error.c_str());
    QVERIFY2(updater::createDataSnapshot(data.toStdWString(), snapshot.toStdWString(), error), error.c_str());
    QVERIFY(write(QDir(data).filePath(QStringLiteral("config.json")), "new config"));
    QVERIFY(write(QDir(data).filePath(QStringLiteral("gamehq.db")), "migrated database"));
    QFile::remove(QDir(data).filePath(QStringLiteral("gamehq.db-wal")));
    QVERIFY(write(QDir(data).filePath(QStringLiteral("gamehq.db-shm")), "new shm"));
    QVERIFY(write(QDir(data).filePath(QStringLiteral("gamehq.db-journal")), "new journal"));
    QVERIFY2(updater::restoreDataSnapshot(data.toStdWString(), snapshot.toStdWString(), error), error.c_str());
    auto read = [](const QString &path) { QFile file(path); file.open(QIODevice::ReadOnly); return file.readAll(); };
    QCOMPARE(read(QDir(data).filePath(QStringLiteral("config.json"))), QByteArray("old config"));
    QCOMPARE(read(QDir(data).filePath(QStringLiteral("gamehq.db"))), QByteArray("old database"));
    QCOMPARE(read(QDir(data).filePath(QStringLiteral("gamehq.db-wal"))), QByteArray("old wal"));
    QCOMPARE(read(QDir(data).filePath(QStringLiteral("gamehq.db-journal"))), QByteArray("old journal"));
    QVERIFY(!QFileInfo::exists(QDir(data).filePath(QStringLiteral("gamehq.db-shm"))));
    QCOMPARE(read(capture), QByteArray("user media"));
}

void UpdaterTransactionTest::failedSnapshotLeavesLiveDataAlone()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-snapshot-failure-XXXXXX")));
    QVERIFY(dir.isValid());
    const QDir root(dir.path());
    const QString json = writeFixture(dir.path(), root.filePath(".update/backup"));
    QVERIFY(stageHealthyRelease(json));
    updater::Transaction tx;
    std::string error;
    QVERIFY2(updater::loadAndValidateTransaction(json.toStdWString(), tx, error), error.c_str());
    tx.restartExecutable = QStringLiteral(HEALTH_FIXTURE_EXE).toStdWString();
    std::ofstream(tx.dataDir / L"config.json") << "settings";
    std::ofstream(tx.dataDir / L"gamehq.db") << "live database";
    // Deny copying the first file but allow renaming it during rollback.
    HANDLE locked = CreateFileW((tx.dataDir / L"config.json").c_str(), GENERIC_READ,
                                FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    QVERIFY(locked != INVALID_HANDLE_VALUE);
    const bool applied = updater::applyUpdate(tx, 5000, error);
    CloseHandle(locked);
    QVERIFY(!applied);
    QVERIFY2(error.find("could not copy") != std::string::npos, error.c_str());
    QVERIFY(!std::filesystem::exists(tx.dataSnapshotDir));
    QFile database(root.filePath("gamehq-data/gamehq.db"));
    QVERIFY(database.open(QIODevice::ReadOnly));
    QCOMPARE(database.readAll(), QByteArray("live database"));
    QTRY_VERIFY_WITH_TIMEOUT(root.exists("previous-started.token"), 5000);
}

void UpdaterTransactionTest::restoresARealSqliteDatabaseAfterFailedMigration()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-sqlite-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString data = QDir(dir.path()).filePath(QStringLiteral("gamehq-data"));
    const QString databasePath = QDir(data).filePath(QStringLiteral("gamehq.db"));
    const QString snapshot = QDir(dir.path()).filePath(QStringLiteral(".update/data-snapshot"));
    QVERIFY(QDir().mkpath(data));

    const auto withDatabase = [&](const auto& operation) {
        const QString connectionName = QUuid::createUuid().toString(QUuid::WithoutBraces);
        bool result = false;
        {
            QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                               connectionName);
            database.setDatabaseName(databasePath);
            if (database.open())
                result = operation(database);
        }
        QSqlDatabase::removeDatabase(connectionName);
        return result;
    };

    QVERIFY(withDatabase([](QSqlDatabase& database) {
        QSqlQuery query(database);
        return query.exec(QStringLiteral("PRAGMA journal_mode=DELETE"))
            && query.exec(QStringLiteral("PRAGMA user_version=7"))
            && query.exec(QStringLiteral(
                "CREATE TABLE captures (id INTEGER PRIMARY KEY, name TEXT NOT NULL)"))
            && query.exec(QStringLiteral("INSERT INTO captures (name) VALUES ('original')"));
    }));

    std::string error;
    QVERIFY2(updater::createDataSnapshot(data.toStdWString(), snapshot.toStdWString(), error),
             error.c_str());

    QVERIFY(withDatabase([](QSqlDatabase& database) {
        QSqlQuery query(database);
        return query.exec(QStringLiteral("ALTER TABLE captures ADD COLUMN migrated TEXT"))
            && query.exec(QStringLiteral("UPDATE captures SET name = 'changed', migrated = 'yes'"))
            && query.exec(QStringLiteral("CREATE TABLE migration_only (id INTEGER)"))
            && query.exec(QStringLiteral("PRAGMA user_version=99"));
    }));

    QVERIFY2(updater::restoreDataSnapshot(data.toStdWString(), snapshot.toStdWString(), error),
             error.c_str());

    QVERIFY(withDatabase([](QSqlDatabase& database) {
        QSqlQuery version(database);
        if (!version.exec(QStringLiteral("PRAGMA user_version")) || !version.next()
            || version.value(0).toInt() != 7)
            return false;

        QSqlQuery capture(database);
        if (!capture.exec(QStringLiteral("SELECT name FROM captures")) || !capture.next()
            || capture.value(0).toString() != QStringLiteral("original"))
            return false;

        QSqlQuery schema(database);
        if (!schema.exec(QStringLiteral(
                "SELECT COUNT(*) FROM sqlite_master WHERE type='table' "
                "AND name='migration_only'"))
            || !schema.next() || schema.value(0).toInt() != 0)
            return false;

        QSqlQuery columns(database);
        if (!columns.exec(QStringLiteral("PRAGMA table_info(captures)")))
            return false;
        int columnCount = 0;
        while (columns.next())
            ++columnCount;
        return columnCount == 2;
    }));
}

// The updated version commits one migration and is killed inside the next. What
// it leaves is a hot rollback journal for ITS pages; next to the restored
// library SQLite would play those pages back into it.
void UpdaterTransactionTest::restoreIgnoresTheJournalOfAKilledMigration()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-journal-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString data = dir.filePath(QStringLiteral("gamehq-data"));
    const QString databasePath = QDir(data).filePath(QStringLiteral("gamehq.db"));
    const QString journalPath = databasePath + QStringLiteral("-journal");
    const QString killedPath = dir.filePath(QStringLiteral("killed.db"));
    const QString snapshot = dir.filePath(QStringLiteral(".update/data-snapshot"));
    QVERIFY(QDir().mkpath(data));

    const auto withDatabase = [&](const auto &operation) {
        const QString connectionName = QUuid::createUuid().toString(QUuid::WithoutBraces);
        bool result = false;
        {
            QSqlDatabase database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                               connectionName);
            database.setDatabaseName(databasePath);
            if (database.open())
                result = operation(database);
        }
        QSqlDatabase::removeDatabase(connectionName);
        return result;
    };
    const auto run = [](QSqlDatabase &database, const QStringList &statements) {
        QSqlQuery query(database);
        for (const QString &statement : statements) {
            if (!query.exec(statement)) {
                qWarning() << statement << query.lastError().text();
                return false;
            }
        }
        return true;
    };

    QVERIFY(withDatabase([&](QSqlDatabase &database) {
        return run(database, {
            QStringLiteral("CREATE TABLE captures (id INTEGER PRIMARY KEY, name TEXT NOT NULL, pad BLOB)"),
            QStringLiteral("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 2000) "
                           "INSERT INTO captures SELECT i, 'original', zeroblob(400) FROM n"),
            QStringLiteral("PRAGMA user_version = 8") });
    }));
    std::string error;
    QVERIFY2(updater::createDataSnapshot(data.toStdWString(), snapshot.toStdWString(), error), error.c_str());

    QVERIFY(withDatabase([&](QSqlDatabase &database) {
        // A small page cache spills the open transaction to disk, as a real
        // library-sized migration does. The files are copied at that moment:
        // exactly what stays behind when the process is killed.
        return run(database, {
                   QStringLiteral("UPDATE captures SET name = 'migrated', pad = randomblob(400)"),
                   QStringLiteral("CREATE TABLE migration_only AS SELECT * FROM captures"),
                   QStringLiteral("PRAGMA user_version = 9"),
                   QStringLiteral("PRAGMA cache_size = 5"),
                   QStringLiteral("BEGIN"),
                   QStringLiteral("UPDATE captures SET name = 'interrupted', pad = randomblob(400)") })
            && QFile::copy(databasePath, killedPath)
            && QFile::copy(journalPath, killedPath + QStringLiteral("-journal"))
            && run(database, { QStringLiteral("ROLLBACK") });
    }));
    QVERIFY(QFile::remove(databasePath));
    QVERIFY(QFile::rename(killedPath, databasePath));
    QVERIFY(QFile::rename(killedPath + QStringLiteral("-journal"), journalPath));
    QVERIFY(QFileInfo(journalPath).size() > 4096);

    QVERIFY2(updater::restoreDataSnapshot(data.toStdWString(), snapshot.toStdWString(), error), error.c_str());

    QVERIFY(!QFileInfo::exists(journalPath));
    QVERIFY(!QFileInfo::exists(journalPath + QStringLiteral(".failed-update.backup")));
    QVERIFY(withDatabase([](QSqlDatabase &database) {
        const auto value = [&database](const QString &sql) {
            QSqlQuery query(database);
            return query.exec(sql) && query.next() ? query.value(0) : QVariant();
        };
        return value(QStringLiteral("PRAGMA integrity_check")).toString() == QStringLiteral("ok")
            && value(QStringLiteral("PRAGMA user_version")).toInt() == 8
            && value(QStringLiteral("SELECT COUNT(*) FROM captures WHERE name = 'original'")).toInt() == 2000
            && value(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE name = 'migration_only'")) == 0;
    }));
}

void UpdaterTransactionTest::failedRestoreKeepsUntouchedDataFiles()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-datafail-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString data = QDir(dir.path()).filePath(QStringLiteral("gamehq-data"));
    const QString snapshot = QDir(dir.path()).filePath(QStringLiteral(".update/data-snapshot"));
    QDir().mkpath(data);
    auto write = [](const QString &path, const QByteArray &contents) {
        QFile file(path); return file.open(QIODevice::WriteOnly | QIODevice::Truncate)
            && file.write(contents) == contents.size();
    };
    QVERIFY(write(QDir(data).filePath(QStringLiteral("config.json")), "old config"));
    QVERIFY(write(QDir(data).filePath(QStringLiteral("gamehq.db")), "old database"));
    QVERIFY(write(QDir(data).filePath(QStringLiteral("gamehq.db-wal")), "old wal"));
    std::string error;
    QVERIFY2(updater::createDataSnapshot(data.toStdWString(), snapshot.toStdWString(), error), error.c_str());
    // A directory in the gamehq.db slot makes the backup step fail after
    // config.json was already backed up; the rollback must leave the untouched
    // gamehq.db-wal alone instead of deleting every known state file.
    QVERIFY(write(QDir(data).filePath(QStringLiteral("config.json")), "new config"));
    QVERIFY(QFile::remove(QDir(data).filePath(QStringLiteral("gamehq.db"))));
    QVERIFY(QDir().mkpath(QDir(data).filePath(QStringLiteral("gamehq.db"))));
    QVERIFY(write(QDir(data).filePath(QStringLiteral("gamehq.db-wal")), "current wal"));
    QVERIFY(!updater::restoreDataSnapshot(data.toStdWString(), snapshot.toStdWString(), error));
    auto read = [](const QString &path) { QFile file(path); file.open(QIODevice::ReadOnly); return file.readAll(); };
    QCOMPARE(read(QDir(data).filePath(QStringLiteral("config.json"))), QByteArray("new config"));
    QCOMPARE(read(QDir(data).filePath(QStringLiteral("gamehq.db-wal"))), QByteArray("current wal"));
    QVERIFY(QFileInfo(QDir(data).filePath(QStringLiteral("gamehq.db"))).isDir());
    QVERIFY(!QFileInfo::exists(QDir(data).filePath(QStringLiteral("config.json.restore.partial"))));
    QVERIFY(!QFileInfo::exists(QDir(data).filePath(QStringLiteral("config.json.failed-update.backup"))));
}

void UpdaterTransactionTest::swapsOnlyOwnedProgramFiles()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-swap-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString staging = QDir(dir.path()).filePath(QStringLiteral(".update/staging"));
    const QString backup = QDir(dir.path()).filePath(QStringLiteral(".update/backup"));
    QDir().mkpath(QDir(staging).filePath(QStringLiteral("app")));
    QDir().mkpath(QDir(dir.path()).filePath(QStringLiteral("app")));
    auto write = [](const QString &path, const QByteArray &data) { QFile f(path); return f.open(QIODevice::WriteOnly) && f.write(data) == data.size(); };
    QVERIFY(write(QDir(dir.path()).filePath(QStringLiteral("GameHQ.exe")), "old launcher"));
    QVERIFY(write(QDir(dir.path()).filePath(QStringLiteral("app/GameHQ.exe")), "old app"));
    QVERIFY(write(QDir(dir.path()).filePath(QStringLiteral("portable.flag")), "keep"));
    QVERIFY(write(QDir(staging).filePath(QStringLiteral("GameHQ.exe")), "new launcher"));
    QVERIFY(write(QDir(staging).filePath(QStringLiteral("app/GameHQ.exe")), "new app"));
    updater::Transaction tx; tx.packageRoot = dir.path().toStdWString();
    tx.stagingDir = staging.toStdWString(); tx.backupDir = backup.toStdWString();
    tx.healthTokenPath = QDir(dir.path()).filePath(QStringLiteral(".update/healthy.token")).toStdWString();
    std::string error;
    QVERIFY2(updater::swapProgramFiles(tx, error), error.c_str());
    auto read = [](const QString &path) { QFile f(path); f.open(QIODevice::ReadOnly); return f.readAll(); };
    QCOMPARE(read(QDir(dir.path()).filePath(QStringLiteral("GameHQ.exe"))), QByteArray("new launcher"));
    QCOMPARE(read(QDir(backup).filePath(QStringLiteral("app/GameHQ.exe"))), QByteArray("old app"));
    QCOMPARE(read(QDir(dir.path()).filePath(QStringLiteral("portable.flag"))), QByteArray("keep"));
}

void UpdaterTransactionTest::lockedFileAbortsAndRollsBack()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-locked-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString staging = QDir(dir.path()).filePath(QStringLiteral(".update/staging"));
    const QString backup = QDir(dir.path()).filePath(QStringLiteral(".update/backup"));
    QDir().mkpath(staging);
    auto write = [](const QString &path, const QByteArray &data) { QFile f(path); return f.open(QIODevice::WriteOnly) && f.write(data) == data.size(); };
    const QString live = QDir(dir.path()).filePath(QStringLiteral("GameHQ.exe"));
    const QString incoming = QDir(staging).filePath(QStringLiteral("GameHQ.exe"));
    QVERIFY(write(live, "old")); QVERIFY(write(incoming, "new"));
    HANDLE lock = CreateFileW(live.toStdWString().c_str(), GENERIC_READ, FILE_SHARE_READ,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    QVERIFY(lock != INVALID_HANDLE_VALUE);
    updater::Transaction tx; tx.packageRoot = dir.path().toStdWString();
    tx.stagingDir = staging.toStdWString(); tx.backupDir = backup.toStdWString();
    tx.healthTokenPath = QDir(dir.path()).filePath(QStringLiteral(".update/healthy.token")).toStdWString();
    std::string error;
    QVERIFY(!updater::swapProgramFiles(tx, error));
    CloseHandle(lock);
    QFile oldFile(live); QVERIFY(oldFile.open(QIODevice::ReadOnly)); QCOMPARE(oldFile.readAll(), QByteArray("old"));
    QFile newFile(incoming); QVERIFY(newFile.open(QIODevice::ReadOnly)); QCOMPARE(newFile.readAll(), QByteArray("new"));
    QVERIFY(!QFileInfo::exists(backup));
}

void UpdaterTransactionTest::healthyStartPublishesToken()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-health-XXXXXX")));
    QVERIFY(dir.isValid());
    updater::Transaction tx;
    tx.packageRoot = dir.path().toStdWString();
    tx.restartExecutable = QStringLiteral(HEALTH_FIXTURE_EXE).toStdWString();
    tx.healthTokenPath = QDir(dir.path()).filePath(QStringLiteral("healthy.token")).toStdWString();
    tx.expectedVersion = "9.8.7";
    std::string error;
    QVERIFY2(updater::launchAndWaitForHealth(tx, 5000, error), error.c_str());
    QFile token(QString::fromStdWString(tx.healthTokenPath.wstring()));
    QVERIFY(token.open(QIODevice::ReadOnly));
    QCOMPARE(token.readAll().trimmed(), QByteArray("9.8.7"));
}

void UpdaterTransactionTest::missingHealthTokenTimesOut()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-timeout-XXXXXX")));
    QVERIFY(dir.isValid());
    updater::Transaction tx;
    tx.packageRoot = dir.path().toStdWString();
    tx.restartExecutable = QStringLiteral(HEALTH_FIXTURE_EXE).toStdWString();
    tx.healthTokenPath = QDir(dir.path()).filePath(QStringLiteral("healthy.token")).toStdWString();
    tx.expectedVersion = "9.9.7";
    std::string error;
    QVERIFY(!updater::launchAndWaitForHealth(tx, 500, error));
    QVERIFY(QString::fromStdString(error).contains(QStringLiteral("timed out")));
}

void UpdaterTransactionTest::exitedApplicationFailsWithoutWaitingOutTheDeadline()
{
    // The deadline is a generous bound for slow first starts; an application
    // that already exited must still be reported at once.
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-exited-XXXXXX")));
    QVERIFY(dir.isValid());
    updater::Transaction tx;
    tx.packageRoot = dir.path().toStdWString();
    tx.restartExecutable = QStringLiteral(HEALTH_FIXTURE_EXE).toStdWString();
    tx.healthTokenPath = QDir(dir.path()).filePath(QStringLiteral("healthy.token")).toStdWString();
    tx.expectedVersion = "9.9.8";
    std::string error;
    QElapsedTimer timer;
    timer.start();
    QVERIFY(!updater::launchAndWaitForHealth(tx, updater::kHealthTimeoutMs, error));
    QVERIFY2(timer.elapsed() < 15000, QByteArray::number(timer.elapsed()).constData());
    QVERIFY2(QString::fromStdString(error).contains(QStringLiteral("exited without")), error.c_str());
}

void UpdaterTransactionTest::recoveryKeepsAnUpdateThatAlreadyReportedHealth()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-keep-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString update = QDir(dir.path()).filePath(QStringLiteral(".update"));
    const QString staging = QDir(update).filePath(QStringLiteral("staging"));
    const QString backup = QDir(update).filePath(QStringLiteral("backup"));
    const QString snapshot = QDir(update).filePath(QStringLiteral("data-snapshot"));
    const QString data = QDir(dir.path()).filePath(QStringLiteral("gamehq-data"));
    QDir().mkpath(staging);
    QDir().mkpath(data);
    auto write = [](const QString &path, const QByteArray &bytes) {
        QFile file(path); return file.open(QIODevice::WriteOnly | QIODevice::Truncate)
            && file.write(bytes) == bytes.size();
    };
    const QString liveExe = QDir(dir.path()).filePath(QStringLiteral("GameHQ.exe"));
    QVERIFY(write(liveExe, "old program"));
    QVERIFY(write(QDir(staging).filePath(QStringLiteral("GameHQ.exe")), "new program"));
    QVERIFY(write(QDir(data).filePath(QStringLiteral("config.json")), "old config"));
    std::string error;
    QVERIFY2(updater::createDataSnapshot(data.toStdWString(), snapshot.toStdWString(), error), error.c_str());
    QVERIFY(write(QDir(data).filePath(QStringLiteral("config.json")), "migrated config"));
    updater::Transaction tx;
    tx.packageRoot = dir.path().toStdWString(); tx.stagingDir = staging.toStdWString();
    tx.backupDir = backup.toStdWString(); tx.dataDir = data.toStdWString();
    tx.dataSnapshotDir = snapshot.toStdWString();
    tx.healthTokenPath = QDir(update).filePath(QStringLiteral("healthy.token")).toStdWString();
    tx.restartExecutable = QStringLiteral(HEALTH_FIXTURE_EXE).toStdWString();
    tx.expectedVersion = "9.8.7";
    QVERIFY2(updater::swapProgramFiles(tx, error), error.c_str());
    QVERIFY2(updater::writeTransactionPhase(tx, "validating", error), error.c_str());
    // The new application published health, then the helper stopped before it
    // could record the "healthy" phase.
    QVERIFY(write(QString::fromStdWString(tx.healthTokenPath.wstring()), "9.8.7\n"));
    QVERIFY2(updater::recoverInterruptedUpdate(tx, error), error.c_str());
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(
        QDir(dir.path()).filePath(QStringLiteral("previous-started.token"))), 2000);
    QFile program(liveExe); QVERIFY(program.open(QIODevice::ReadOnly));
    QCOMPARE(program.readAll(), QByteArray("new program"));
    QFile config(QDir(data).filePath(QStringLiteral("config.json")));
    QVERIFY(config.open(QIODevice::ReadOnly)); QCOMPARE(config.readAll(), QByteArray("migrated config"));
    QFile phase(QDir(update).filePath(QStringLiteral("transaction.phase")));
    QVERIFY(phase.open(QIODevice::ReadOnly)); QCOMPARE(phase.readAll().trimmed(), QByteArray("healthy"));

    // A token naming another version proves nothing: that still rolls back.
    QFile::remove(QDir(dir.path()).filePath(QStringLiteral("previous-started.token")));
    phase.close();
    config.close();
    program.close();
    QVERIFY2(updater::writeTransactionPhase(tx, "validating", error), error.c_str());
    QVERIFY(write(QString::fromStdWString(tx.healthTokenPath.wstring()), "9.8.6\n"));
    QVERIFY2(updater::recoverInterruptedUpdate(tx, error), error.c_str());
    QVERIFY(phase.open(QIODevice::ReadOnly)); QCOMPARE(phase.readAll().trimmed(), QByteArray("rolled_back"));
    QVERIFY(config.open(QIODevice::ReadOnly)); QCOMPARE(config.readAll(), QByteArray("old config"));
    QVERIFY(program.open(QIODevice::ReadOnly)); QCOMPARE(program.readAll(), QByteArray("old program"));
    // The rollback restarted the fixture: wait for its token so it is not
    // written after the temporary directory is gone (a stray folder in cwd).
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(
        QDir(dir.path()).filePath(QStringLiteral("previous-started.token"))), 2000);
}

void UpdaterTransactionTest::withinRootHelperRejectsEscapes()
{
    using path_containment::isWithinRoot;
    const std::wstring root = L"C:\\GameHQ\\.update";
    QVERIFY(isWithinRoot(root, L"C:\\GameHQ\\.update\\healthy.token"));
    QVERIFY(isWithinRoot(root, L"c:/gamehq/.UPDATE/staging/app"));          // case + separators
    QVERIFY(isWithinRoot(root, L"C:\\GameHQ\\.update\\a\\..\\healthy.token"));
    QVERIFY(isWithinRoot(L"C:\\GameHQ\\.update\\", L"C:\\GameHQ\\.update\\x"));
    QVERIFY(!isWithinRoot(root, root));
    QVERIFY(isWithinRoot(root, root, true));
    QVERIFY(!isWithinRoot(root, L"C:\\GameHQ\\.update\\..\\escaped.token"));
    QVERIFY(!isWithinRoot(root, L"C:/GameHQ/.update/../../Windows/x"));
    QVERIFY(!isWithinRoot(root, L"C:\\GameHQ\\.update2\\healthy.token"));  // name prefix only
    QVERIFY(!isWithinRoot(root, L"D:\\GameHQ\\.update\\healthy.token"));   // other drive
    QVERIFY(!isWithinRoot(root, L"\\\\server\\share\\GameHQ\\.update\\x")); // UNC
    QVERIFY(!isWithinRoot(root, L"\\\\?\\C:\\GameHQ\\.update\\..\\x"));    // unnormalised device path
    QVERIFY(!isWithinRoot(root, L"GameHQ\\.update\\x"));                   // relative
    QVERIFY(!isWithinRoot(root, L"C:GameHQ\\.update\\x"));                 // drive-relative
    QVERIFY(!isWithinRoot(root, L""));
    const std::wstring share = L"\\\\server\\share\\GameHQ";
    QVERIFY(isWithinRoot(share, L"\\\\SERVER\\share\\GameHQ\\app\\GameHQ.exe"));
    QVERIFY(!isWithinRoot(share, L"\\\\other\\share\\GameHQ\\app"));
    QVERIFY(!isWithinRoot(share, L"C:\\GameHQ\\app"));
}

void UpdaterTransactionTest::rejectsReservedWindowsNames()
{
    const QByteArray manifest = R"({"schemaVersion":1,"productId":"underfusion.gamehq","appVersion":"9.8.7","layoutVersion":1,"minimumUpdaterVersion":"0.6.10"})";
    for (const QByteArray &hostile : { QByteArray("app/CON"), QByteArray("app/nul.txt"),
                                       QByteArray("app/Com1.dll"), QByteArray("app/LPT9"),
                                       QByteArray("app/GameHQ.exe."), QByteArray("app/x "),
                                       QByteArray("app/a*b"), QByteArray("app/AUX /x") }) {
        QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-reserved-XXXXXX")));
        QVERIFY(dir.isValid());
        const QString transaction = writeFixture(
            dir.path(), QDir(dir.path()).filePath(QStringLiteral(".update/backup")));
        const QString package = QDir(dir.path()).filePath(
            QStringLiteral(".update/downloads/GameHQ-9.8.7-win64-update.zip"));
        QVERIFY(writeZip(package, {{"GameHQ.exe", "launcher"}, {"app/GameHQ.exe", "application"},
                                   {"update-package.json", manifest}, {hostile, "hostile"}}));
        QVERIFY(syncTransactionHash(transaction, package));
        QScopedPointer<QProcess> process(runHelper(QStringLiteral("--stage"), transaction, this));
        QVERIFY(process->waitForFinished(10000));
        QVERIFY2(process->exitCode() != 0, hostile.constData());
        QVERIFY2(process->readAllStandardError().contains("reserved or invalid Windows file name"),
                 hostile.constData());
        QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral(".update/staging"))));
    }
}

void UpdaterTransactionTest::stagingHoldsTheVerifiedPackageAgainstWriters()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-handle-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString transaction = writeFixture(
        dir.path(), QDir(dir.path()).filePath(QStringLiteral(".update/backup")));
    const QString package = QDir(dir.path()).filePath(
        QStringLiteral(".update/downloads/GameHQ-9.8.7-win64-update.zip"));
    const QByteArray manifest = R"({"schemaVersion":1,"productId":"underfusion.gamehq","appVersion":"9.8.7","layoutVersion":1,"minimumUpdaterVersion":"0.6.10"})";
    QVERIFY(writeZip(package, {{"GameHQ.exe", "launcher"}, {"app/GameHQ.exe", "application"},
                               {"update-package.json", manifest}}));
    QVERIFY(syncTransactionHash(transaction, package));
    // Verification and extraction read one handle that denies writers, so a
    // package another process can still write to is refused outright.
    QFile writer(package);
    QVERIFY(writer.open(QIODevice::ReadWrite));
    QScopedPointer<QProcess> blocked(runHelper(QStringLiteral("--stage"), transaction, this));
    QVERIFY(blocked->waitForFinished(10000));
    QVERIFY(blocked->exitCode() != 0);
    QVERIFY(blocked->readAllStandardError().contains("exclusively"));
    QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral(".update/staging"))));
    writer.close();
    QScopedPointer<QProcess> staged(runHelper(QStringLiteral("--stage"), transaction, this));
    QVERIFY(staged->waitForFinished(10000));
    QCOMPARE(staged->exitCode(), 0);
    QFile app(QDir(dir.path()).filePath(QStringLiteral(".update/staging/app/GameHQ.exe")));
    QVERIFY(app.open(QIODevice::ReadOnly));
    QCOMPARE(app.readAll(), QByteArray("application"));
}

void UpdaterTransactionTest::refusesOlderVersionAndForeignDataDir()
{
    // An older, validly signed release is refused by the installed floor.
    {
        QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-floor-XXXXXX")));
        QVERIFY(dir.isValid());
        const QString transaction = writeFixture(
            dir.path(), QDir(dir.path()).filePath(QStringLiteral(".update/backup")));
        const QString package = QDir(dir.path()).filePath(
            QStringLiteral(".update/downloads/GameHQ-0.0.1-win64-update.zip"));
        const QByteArray manifest = R"({"schemaVersion":1,"productId":"underfusion.gamehq","appVersion":"0.0.1","layoutVersion":1,"minimumUpdaterVersion":"0.0.1"})";
        QVERIFY(writeZip(package, {{"GameHQ.exe", "launcher"}, {"app/GameHQ.exe", "application"},
                                   {"update-package.json", manifest}}));
        QFile file(transaction);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QJsonObject object = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        object.insert(QStringLiteral("expectedVersion"), QStringLiteral("0.0.1"));
        object.insert(QStringLiteral("packagePath"), QDir::toNativeSeparators(package));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QVERIFY(file.write(QJsonDocument(object).toJson(QJsonDocument::Compact)) > 0);
        file.close();
        QVERIFY(syncTransactionHash(transaction, package));
        QScopedPointer<QProcess> process(runHelper(QStringLiteral("--stage"), transaction, this));
        QVERIFY(process->waitForFinished(10000));
        QVERIFY(process->exitCode() != 0);
        QVERIFY(process->readAllStandardError().contains("older than the installed version"));
        QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral(".update/staging"))));
    }
    // dataDir is snapshotted and restored, so it must be a GameHQ data
    // location, never an arbitrary folder or one covering the program files.
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-datadir-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString transaction = writeFixture(
        dir.path(), QDir(dir.path()).filePath(QStringLiteral(".update/backup")));
    QFile file(transaction);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject original = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    const QString sibling = QFileInfo(dir.path()).absolutePath() + QStringLiteral("/elsewhere");
    for (const QString &dataDir : { sibling, dir.path(),
                                    QDir(dir.path()).filePath(QStringLiteral(".update/data")) }) {
        QJsonObject object = original;
        object.insert(QStringLiteral("dataDir"), QDir::toNativeSeparators(QDir::cleanPath(dataDir)));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QVERIFY(file.write(QJsonDocument(object).toJson(QJsonDocument::Compact)) > 0);
        file.close();
        QProcess process;
        process.start(QStringLiteral(UPDATER_EXE), { QStringLiteral("--dry-run"), transaction });
        QVERIFY(process.waitForFinished(10000));
        QVERIFY2(process.exitCode() != 0, qPrintable(dataDir));
        QVERIFY2(process.readAllStandardError().contains("not a GameHQ data location"), qPrintable(dataDir));
    }
}

void UpdaterTransactionTest::failedHealthRollbackRestoresProgramAndData()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-rollback-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString update = QDir(dir.path()).filePath(QStringLiteral(".update"));
    const QString staging = QDir(update).filePath(QStringLiteral("staging"));
    const QString backup = QDir(update).filePath(QStringLiteral("backup"));
    const QString snapshot = QDir(update).filePath(QStringLiteral("data-snapshot"));
    const QString data = QDir(dir.path()).filePath(QStringLiteral("gamehq-data"));
    const QString captures = QDir(dir.path()).filePath(QStringLiteral("Captures"));
    QDir().mkpath(QDir(staging).filePath(QStringLiteral("app")));
    QDir().mkpath(QDir(dir.path()).filePath(QStringLiteral("app")));
    QDir().mkpath(data);
    QDir().mkpath(captures);
    auto write = [](const QString &path, const QByteArray &bytes) {
        QFile file(path); return file.open(QIODevice::WriteOnly | QIODevice::Truncate)
            && file.write(bytes) == bytes.size();
    };
    const QString liveExe = QDir(dir.path()).filePath(QStringLiteral("GameHQ.exe"));
    QVERIFY(write(liveExe, "old program"));
    QVERIFY(write(QDir(staging).filePath(QStringLiteral("GameHQ.exe")), "new program"));
    QVERIFY(write(QDir(data).filePath(QStringLiteral("config.json")), "old config"));
    QVERIFY(write(QDir(captures).filePath(QStringLiteral("clip.mp4")), "user media"));
    QVERIFY(write(QDir(dir.path()).filePath(QStringLiteral("portable.flag")), "keep portable"));
    std::string error;
    QVERIFY2(updater::createDataSnapshot(data.toStdWString(), snapshot.toStdWString(), error), error.c_str());
    QVERIFY(write(QDir(data).filePath(QStringLiteral("config.json")), "new config"));
    updater::Transaction tx;
    tx.packageRoot = dir.path().toStdWString(); tx.stagingDir = staging.toStdWString();
    tx.backupDir = backup.toStdWString(); tx.dataDir = data.toStdWString();
    tx.dataSnapshotDir = snapshot.toStdWString();
    tx.healthTokenPath = QDir(update).filePath(QStringLiteral("healthy.token")).toStdWString();
    tx.restartExecutable = QStringLiteral(HEALTH_FIXTURE_EXE).toStdWString();
    QVERIFY2(updater::swapProgramFiles(tx, error), error.c_str());
    QVERIFY2(updater::writeTransactionPhase(tx, "validating", error), error.c_str());
    QVERIFY2(updater::recoverInterruptedUpdate(tx, error), error.c_str());
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(
        QDir(dir.path()).filePath(QStringLiteral("previous-started.token"))), 2000);
    QFile program(liveExe); QVERIFY(program.open(QIODevice::ReadOnly));
    QCOMPARE(program.readAll(), QByteArray("old program"));
    QFile config(QDir(data).filePath(QStringLiteral("config.json")));
    QVERIFY(config.open(QIODevice::ReadOnly)); QCOMPARE(config.readAll(), QByteArray("old config"));
    QFile clip(QDir(captures).filePath(QStringLiteral("clip.mp4")));
    QVERIFY(clip.open(QIODevice::ReadOnly)); QCOMPARE(clip.readAll(), QByteArray("user media"));
    QFile portable(QDir(dir.path()).filePath(QStringLiteral("portable.flag")));
    QVERIFY(portable.open(QIODevice::ReadOnly)); QCOMPARE(portable.readAll(), QByteArray("keep portable"));
    QVERIFY(!QFileInfo::exists(backup));
    QFile phase(QDir(update).filePath(QStringLiteral("transaction.phase")));
    QVERIFY(phase.open(QIODevice::ReadOnly)); QCOMPARE(phase.readAll().trimmed(), QByteArray("rolled_back"));
    QVERIFY(!QFileInfo::exists(QDir(update).filePath(QStringLiteral("maintenance.lock"))));
}

void UpdaterTransactionTest::interruptedMixedSwapRecoversPreviousProgram()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-interrupted-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString update = QDir(dir.path()).filePath(QStringLiteral(".update"));
    const QString staging = QDir(update).filePath(QStringLiteral("staging"));
    const QString backup = QDir(update).filePath(QStringLiteral("backup"));
    QDir().mkpath(QDir(staging).filePath(QStringLiteral("app")));
    QDir().mkpath(QDir(dir.path()).filePath(QStringLiteral("app")));
    auto write = [](const QString &path, const QByteArray &bytes) {
        QFile file(path); return file.open(QIODevice::WriteOnly)
            && file.write(bytes) == bytes.size();
    };
    QVERIFY(write(QDir(dir.path()).filePath(QStringLiteral("GameHQ.exe")), "old root"));
    QVERIFY(write(QDir(dir.path()).filePath(QStringLiteral("app/GameHQ.exe")), "old app"));
    QVERIFY(write(QDir(staging).filePath(QStringLiteral("GameHQ.exe")), "new root"));
    QVERIFY(write(QDir(staging).filePath(QStringLiteral("app/GameHQ.exe")), "new app"));
    updater::Transaction tx;
    tx.packageRoot = dir.path().toStdWString(); tx.stagingDir = staging.toStdWString();
    tx.backupDir = backup.toStdWString();
    tx.dataDir = QDir(dir.path()).filePath(QStringLiteral("gamehq-data")).toStdWString();
    tx.dataSnapshotDir = QDir(update).filePath(QStringLiteral("data-snapshot")).toStdWString();
    tx.healthTokenPath = QDir(update).filePath(QStringLiteral("healthy.token")).toStdWString();
    tx.restartExecutable = QStringLiteral(HEALTH_FIXTURE_EXE).toStdWString();
    std::string error;
    QVERIFY2(updater::swapProgramFiles(tx, error), error.c_str());
    QVERIFY(QDir().rename(QDir(dir.path()).filePath(QStringLiteral("app")),
                          QDir(staging).filePath(QStringLiteral("app"))));
    QVERIFY(QDir().rename(QDir(backup).filePath(QStringLiteral("app")),
                          QDir(dir.path()).filePath(QStringLiteral("app"))));
    QVERIFY2(updater::recoverInterruptedUpdate(tx, error), error.c_str());
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(
        QDir(dir.path()).filePath(QStringLiteral("previous-started.token"))), 2000);
    auto read = [](const QString &path) { QFile file(path); file.open(QIODevice::ReadOnly); return file.readAll(); };
    QCOMPARE(read(QDir(dir.path()).filePath(QStringLiteral("GameHQ.exe"))), QByteArray("old root"));
    QCOMPARE(read(QDir(dir.path()).filePath(QStringLiteral("app/GameHQ.exe"))), QByteArray("old app"));
    QVERIFY(!QFileInfo::exists(backup));
}

void UpdaterTransactionTest::clockRollbackLaunchRecoversMixedInstall()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-clock-recovery-XXXXXX")));
    QVERIFY(dir.isValid());
    const QDir root(dir.path());
    const auto json = writeFixture(dir.path(), root.filePath(".update/backup"));
    updater::Transaction tx;
    std::string error;
    QVERIFY2(updater::loadAndValidateTransaction(json.toStdWString(), tx, error), error.c_str());
    QVERIFY(root.mkpath(".update/staging"));
    QVERIFY(root.mkpath("app"));
    QVERIFY(QFile::copy(QStringLiteral(HEALTH_FIXTURE_EXE), root.filePath("GameHQ.exe")));
    QVERIFY(QFile::copy(QStringLiteral(LAUNCHER_EXE), root.filePath(".update/staging/GameHQ.exe")));
    QVERIFY(QFile::copy(QStringLiteral(UPDATER_EXE), root.filePath("GameHQUpdater.exe")));
    std::ofstream(tx.packageRoot / L"app" / L"sentinel") << "previous app";
    std::ofstream(tx.dataDir / L"config.json") << "previous data";
    QVERIFY2(updater::createDataSnapshot(tx.dataDir, tx.dataSnapshotDir, error), error.c_str());
    QCOMPARE(maintenance::assessRecovery(tx.packageRoot).action, maintenance::RecoveryAction::Blocked);
    std::ofstream(tx.dataDir / L"config.json") << "new data";
    QVERIFY2(updater::swapProgramFiles(tx, error), error.c_str());
    QVERIFY(!root.exists("app"));
    QVERIFY2(maintenance::begin(tx.packageRoot, error), error.c_str());
    const auto marker = tx.packageRoot / L".update" / L"maintenance.lock";
    const auto now = std::filesystem::file_time_type::clock::now();
    std::filesystem::last_write_time(marker, now + std::chrono::hours(24));
    QCOMPARE(maintenance::inspect(tx.packageRoot, true, now).state, maintenance::State::Active);
    QCOMPARE(maintenance::inspect(tx.packageRoot, false, now).state, maintenance::State::StaleRecovery);

    QProcess launcher;
    launcher.start(root.filePath("GameHQ.exe"), {QStringLiteral("--smoke-test")});
    QVERIFY(launcher.waitForFinished(5000));
    QCOMPARE(launcher.exitCode(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(root.exists("previous-started.token"), 10000);
    QFile data(root.filePath("gamehq-data/config.json"));
    QVERIFY(data.open(QIODevice::ReadOnly));
    QCOMPARE(data.readAll(), QByteArray("previous data"));
    QVERIFY(root.exists("app/sentinel"));
    QVERIFY(!std::filesystem::exists(marker));
    QCOMPARE(maintenance::assessRecovery(tx.packageRoot).action, maintenance::RecoveryAction::None);
    QVERIFY(removeRestartedFixture(root));
}

// Recovery only puts back what is on disk. A scanner that quarantined the
// download must not leave GameHQ unable to start.
void UpdaterTransactionTest::recoversWithoutTheDownloadedPackage()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-recover-nozip-XXXXXX")));
    QVERIFY(dir.isValid());
    const QDir root(dir.path());
    const auto json = writeFixture(dir.path(), root.filePath(".update/backup"));
    updater::Transaction tx;
    std::string error;
    QVERIFY2(updater::loadAndValidateTransaction(json.toStdWString(), tx, error), error.c_str());
    QVERIFY(root.mkpath(".update/staging/app"));
    QVERIFY(root.mkpath("app"));
    QVERIFY(QFile::copy(QStringLiteral(HEALTH_FIXTURE_EXE), root.filePath("GameHQ.exe")));
    std::ofstream(tx.stagingDir / L"GameHQ.exe") << "new launcher";
    std::ofstream(tx.packageRoot / L"app" / L"sentinel") << "previous app";
    std::ofstream(tx.stagingDir / L"app" / L"sentinel") << "new app";
    std::ofstream(tx.dataDir / L"config.json") << "previous data";
    QVERIFY2(updater::createDataSnapshot(tx.dataDir, tx.dataSnapshotDir, error), error.c_str());
    std::ofstream(tx.dataDir / L"config.json") << "new data";
    QVERIFY2(updater::swapProgramFiles(tx, error), error.c_str());
    QVERIFY2(updater::writeTransactionPhase(tx, "validating", error), error.c_str());
    QVERIFY(QDir(root.filePath(".update/downloads")).removeRecursively());

    // Every mode that reads the package keeps its full verification.
    for (const auto &mode : {QStringLiteral("--dry-run"), QStringLiteral("--stage")}) {
        QScopedPointer<QProcess> installing(runHelper(mode, json, this));
        QVERIFY(installing->waitForFinished(10000));
        QCOMPARE(installing->exitCode(), 2);
        QVERIFY(installing->readAllStandardError().contains("verified update package is missing"));
    }
    QProcess applying;
    applying.start(QStringLiteral(UPDATER_EXE), { QStringLiteral("--apply"), json,
                                                  QUuid::createUuid().toString(QUuid::Id128) });
    QVERIFY(applying.waitForFinished(10000));
    QCOMPARE(applying.exitCode(), 2);
    QVERIFY(!root.exists("previous-started.token"));

    QScopedPointer<QProcess> helper(runHelper(QStringLiteral("--recover"), json, this));
    QVERIFY(helper->waitForFinished(10000));
    QVERIFY2(helper->exitCode() == 0, helper->readAllStandardError().constData());
    QTRY_VERIFY_WITH_TIMEOUT(root.exists("previous-started.token"), 10000);
    const auto read = [&root](const QString &path) {
        QFile file(root.filePath(path));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    QCOMPARE(read("app/sentinel"), QByteArray("previous app"));
    QCOMPARE(read("gamehq-data/config.json"), QByteArray("previous data"));
    QCOMPARE(maintenance::assessRecovery(tx.packageRoot).phase, std::string("rolled_back"));
    QVERIFY(removeRestartedFixture(root));
}

void UpdaterTransactionTest::confirmsHealthWithoutTheDownloadedPackage()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-confirm-nozip-XXXXXX")));
    QVERIFY(dir.isValid());
    const QDir root(dir.path());
    const auto json = writeFixture(dir.path(), root.filePath(".update/backup"));
    QVERIFY(!json.isEmpty());
    QVERIFY(QFile::copy(QStringLiteral(HEALTH_FIXTURE_EXE), root.filePath("GameHQ.exe")));
    const std::filesystem::path update = root.filePath(".update").toStdWString();
    std::ofstream(update / L"transaction.phase") << "validating\n";
    std::ofstream(update / L"healthy.token") << "9.8.7\n";
    QVERIFY(QDir(root.filePath(".update/downloads")).removeRecursively());
    QScopedPointer<QProcess> helper(runHelper(QStringLiteral("--confirm-health"), json, this));
    QVERIFY(helper->waitForFinished(10000));
    QVERIFY2(helper->exitCode() == 0, helper->readAllStandardError().constData());
    QTRY_VERIFY_WITH_TIMEOUT(root.exists("previous-started.token"), 10000);
    QCOMPARE(maintenance::assessRecovery(update.parent_path()).phase, std::string("healthy"));
    QVERIFY(removeRestartedFixture(root));
}

void UpdaterTransactionTest::restoreModesStillRefuseForeignPaths()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-recover-escape-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString json = writeFixture(dir.path(), QDir(dir.path()).filePath(QStringLiteral(".update/backup")));
    QVERIFY(!json.isEmpty());
    QFile file(json);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject original = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    const QString outside = QDir::toNativeSeparators(
        QDir(dir.path()).absoluteFilePath(QStringLiteral("../elsewhere")));
    for (const QString &field : { QStringLiteral("stagingDir"), QStringLiteral("backupDir"),
                                  QStringLiteral("restartExecutable"), QStringLiteral("healthTokenPath"),
                                  QStringLiteral("dataDir"), QStringLiteral("dataSnapshotDir") }) {
        QJsonObject changed = original;
        changed.insert(field, outside);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(QJsonDocument(changed).toJson(QJsonDocument::Compact));
        file.close();
        for (const auto &mode : {QStringLiteral("--recover"), QStringLiteral("--confirm-health")}) {
            QScopedPointer<QProcess> helper(runHelper(mode, json, this));
            QVERIFY(helper->waitForFinished(10000));
            QVERIFY2(helper->exitCode() == 2, qPrintable(field));
        }
    }
}

void UpdaterTransactionTest::uncertainRecoveryPreservesEvidence()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-clock-evidence-XXXXXX")));
    QVERIFY(dir.isValid());
    updater::Transaction tx;
    tx.packageRoot = dir.path().toStdWString();
    const auto update = tx.packageRoot / L".update";
    tx.backupDir = update / L"backup";
    tx.dataSnapshotDir = update / L"data-snapshot";
    tx.healthTokenPath = update / L"healthy.token";
    std::filesystem::create_directories(tx.backupDir);
    std::ofstream(tx.backupDir / L"sentinel") << "previous program";
    std::string error;
    for (int attempt = 0; attempt < 2; ++attempt) {
        QCOMPARE(maintenance::assessRecovery(tx.packageRoot).action, maintenance::RecoveryAction::Blocked);
        QVERIFY(!updater::recoverInterruptedUpdate(tx, error));
        QVERIFY(std::filesystem::exists(tx.backupDir / L"sentinel"));
    }
    QVERIFY(!updater::applyUpdate(tx, 5000, error));
    QVERIFY(error.find("unfinished update") != std::string::npos);
    QVERIFY(!std::filesystem::exists(update / L"transaction.phase"));
    QVERIFY(std::filesystem::exists(tx.backupDir / L"sentinel"));
    std::ofstream(update / L"swap.manifest") << "truncated";
    QVERIFY(!updater::recoverInterruptedUpdate(tx, error));
    QVERIFY(std::filesystem::exists(update / L"swap.manifest"));
    QVERIFY(std::filesystem::exists(tx.backupDir / L"sentinel"));
    const auto phase = update / L"transaction.phase";
    std::ofstream(phase) << "healthy\n";
    HANDLE locked = CreateFileW(phase.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    QVERIFY(locked != INVALID_HANDLE_VALUE);
    const auto action = maintenance::assessRecovery(tx.packageRoot).action;
    CloseHandle(locked);
    QCOMPARE(action, maintenance::RecoveryAction::Blocked);
    QCOMPARE(maintenance::assessRecovery(tx.packageRoot).action, maintenance::RecoveryAction::None);
}

void UpdaterTransactionTest::validatingWithoutRollbackCanOnlyConfirmHealth()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-clock-health-XXXXXX")));
    QVERIFY(dir.isValid());
    const QDir root(dir.path());
    const auto json = writeFixture(dir.path(), root.filePath(".update/backup"));
    QVERIFY(!json.isEmpty());
    // Install the launcher under a separate name so the helper's verified
    // restart target can report success without starting GameHQ.
    QVERIFY(QFile::copy(QStringLiteral(LAUNCHER_EXE), root.filePath("launcher.exe")));
    QVERIFY(QFile::copy(QStringLiteral(UPDATER_EXE), root.filePath("GameHQUpdater.exe")));
    QVERIFY(QFile::copy(QStringLiteral(HEALTH_FIXTURE_EXE), root.filePath("GameHQ.exe")));
    const std::filesystem::path package = dir.path().toStdWString();
    const auto update = package / L".update";
    std::ofstream(update / L"transaction.phase") << "validating\n";
    std::ofstream(update / L"healthy.token") << "9.8.6\n";
    QCOMPARE(maintenance::assessRecovery(package).action, maintenance::RecoveryAction::ConfirmHealth);
    auto *helper = runHelper(QStringLiteral("--confirm-health"), json, this);
    QVERIFY(helper->waitForFinished(5000));
    QCOMPARE(helper->exitCode(), 11);
    QVERIFY(!root.exists("previous-started.token"));
    QCOMPARE(maintenance::assessRecovery(package).action, maintenance::RecoveryAction::ConfirmHealth);

    std::ofstream(update / L"healthy.token") << "9.8.7\n";
    QProcess launcher;
    launcher.start(root.filePath("launcher.exe"), {QStringLiteral("--smoke-test")});
    QVERIFY(launcher.waitForFinished(5000));
    QCOMPARE(launcher.exitCode(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(root.exists("previous-started.token"), 10000);
    QCOMPARE(maintenance::assessRecovery(package).phase, std::string("healthy"));
    QVERIFY(removeRestartedFixture(root));
}

void UpdaterTransactionTest::rejectsPackageRequiringNewerUpdater()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-minimum-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString transaction = writeFixture(
        dir.path(), QDir(dir.path()).filePath(QStringLiteral(".update/backup")));
    const QString package = QDir(dir.path()).filePath(
        QStringLiteral(".update/downloads/GameHQ-9.8.7-win64-update.zip"));
    const QByteArray manifest = R"({"schemaVersion":1,"productId":"underfusion.gamehq","appVersion":"9.8.7","layoutVersion":1,"minimumUpdaterVersion":"99.0.0"})";
    QVERIFY(writeZip(package, {{"GameHQ.exe", "launcher"}, {"app/GameHQ.exe", "application"},
                               {"update-package.json", manifest}}));
    QVERIFY(syncTransactionHash(transaction, package));
    QScopedPointer<QProcess> process(runHelper(QStringLiteral("--stage"), transaction, this));
    QVERIFY(process->waitForFinished(10000));
    QVERIFY(process->exitCode() != 0);
    QVERIFY(process->readAllStandardError().contains("requires a newer updater helper"));
    QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral(".update/staging"))));
}

void UpdaterTransactionTest::promotesOnlySelfTestingPendingHelper()
{
    QTemporaryDir good(QDir::current().filePath(QStringLiteral("tst-updater-promote-XXXXXX")));
    QVERIFY(good.isValid());
    const QString current = QDir(good.path()).filePath(QStringLiteral("GameHQUpdater.exe"));
    const QString pending = QDir(good.path()).filePath(QStringLiteral("GameHQUpdater.pending.exe"));
    QFile old(current); QVERIFY(old.open(QIODevice::WriteOnly)); QVERIFY(old.write("old") == 3); old.close();
    QVERIFY(QFile::copy(QStringLiteral(UPDATER_EXE), pending));
    QVERIFY(launcher::promotePendingUpdater(good.path().toStdWString()));
    QVERIFY(!QFileInfo::exists(pending));
    QVERIFY(QFileInfo(current).size() > 3);

    QTemporaryDir bad(QDir::current().filePath(QStringLiteral("tst-updater-reject-helper-XXXXXX")));
    QVERIFY(bad.isValid());
    const QString badCurrent = QDir(bad.path()).filePath(QStringLiteral("GameHQUpdater.exe"));
    const QString badPending = QDir(bad.path()).filePath(QStringLiteral("GameHQUpdater.pending.exe"));
    QFile existing(badCurrent); QVERIFY(existing.open(QIODevice::WriteOnly)); QVERIFY(existing.write("keep") == 4); existing.close();
    // A real executable that deliberately rejects --self-test avoids involving
    // Windows' slow invalid-image compatibility path while testing the same gate.
    QVERIFY(QFile::copy(QStringLiteral(HEALTH_FIXTURE_EXE), badPending));
    QVERIFY(!launcher::promotePendingUpdater(bad.path().toStdWString()));
    QVERIFY(!QFileInfo::exists(badPending));
    QFile preserved(badCurrent); QVERIFY(preserved.open(QIODevice::ReadOnly));
    QCOMPARE(preserved.readAll(), QByteArray("keep"));
}

void UpdaterTransactionTest::completeApplyCleansStaleStagingAndPreservesUserData()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-apply-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString update = QDir(dir.path()).filePath(QStringLiteral(".update"));
    const QString backup = QDir(update).filePath(QStringLiteral("backup"));
    const QString transactionPath = writeFixture(dir.path(), backup);
    QVERIFY(!transactionPath.isEmpty());
    const QString data = QDir(dir.path()).filePath(QStringLiteral("gamehq-data"));
    const QString captures = QDir(dir.path()).filePath(QStringLiteral("Captures"));
    QDir().mkpath(captures);
    auto write = [](const QString &path, const QByteArray &bytes) {
        QFile file(path); return file.open(QIODevice::WriteOnly | QIODevice::Truncate)
            && file.write(bytes) == bytes.size();
    };
    QVERIFY(write(QDir(dir.path()).filePath(QStringLiteral("GameHQ.exe")), "old root"));
    QVERIFY(write(QDir(data).filePath(QStringLiteral("config.json")), "settings"));
    QVERIFY(write(QDir(captures).filePath(QStringLiteral("clip.mp4")), "user media"));
    const QString staging = QDir(update).filePath(QStringLiteral("staging"));
    QDir().mkpath(staging);
    QVERIFY(write(QDir(staging).filePath(QStringLiteral("abandoned.tmp")), "stale"));
    QVERIFY(stageHealthyRelease(transactionPath));
    updater::Transaction tx;
    std::string error;
    QVERIFY2(updater::loadAndValidateTransaction(transactionPath.toStdWString(), tx, error), error.c_str());
    QVERIFY2(maintenance::begin(dir.path().toStdWString(), error), error.c_str());
    QVERIFY2(updater::applyUpdate(tx, 5000, error), error.c_str());
    auto read = [](const QString &path) { QFile file(path); file.open(QIODevice::ReadOnly); return file.readAll(); };
    QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath(QStringLiteral("portable.flag"))));
    QCOMPARE(read(QDir(data).filePath(QStringLiteral("config.json"))), QByteArray("settings"));
    QCOMPARE(read(QDir(captures).filePath(QStringLiteral("clip.mp4"))), QByteArray("user media"));
    QVERIFY(!QFileInfo::exists(QDir(staging).filePath(QStringLiteral("abandoned.tmp"))));
    QCOMPARE(read(QDir(update).filePath(QStringLiteral("transaction.phase"))).trimmed(), QByteArray("healthy"));
    QVERIFY(!QFileInfo::exists(QDir(update).filePath(QStringLiteral("maintenance.lock"))));
    QCOMPARE(read(QDir(backup).filePath(QStringLiteral("GameHQ.exe"))), QByteArray("old root"));
}


bool UpdaterTransactionTest::stageHealthyRelease(const QString &transactionPath)
{
    QFile fixture(QStringLiteral(HEALTH_FIXTURE_EXE));
    if (!fixture.open(QIODevice::ReadOnly))
        return false;
    const QByteArray newLauncher = fixture.readAll();
    const QString package = QFileInfo(transactionPath).dir().filePath(
        QStringLiteral("downloads/GameHQ-9.8.7-win64-update.zip"));
    const QByteArray manifest = R"({"schemaVersion":1,"productId":"underfusion.gamehq","appVersion":"9.8.7","layoutVersion":1,"minimumUpdaterVersion":"0.6.10"})";
    return !newLauncher.isEmpty()
        && writeZip(package, {{"GameHQ.exe", newLauncher}, {"app/GameHQ.exe", "new app"},
                              {"update-package.json", manifest}})
        && syncTransactionHash(transactionPath, package);
}

void UpdaterTransactionTest::handoffRequiresCallerCommit_data()
{
    QTest::addColumn<QString>("scenario");
    for (const char *name : {"timeout-before-ready", "caller-exits-after-ready", "commit-on-retry"})
        QTest::newRow(name) << QString::fromLatin1(name);
}

void UpdaterTransactionTest::handoffRequiresCallerCommit()
{
    QFETCH(QString, scenario);
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-handoff-XXXXXX")));
    QVERIFY(dir.isValid());
    QProcess caller;
    caller.start(QStringLiteral(HEALTH_FIXTURE_EXE), {QStringLiteral("--handoff-caller")});
    QVERIFY(caller.waitForStarted());
    const QDir update(dir.filePath(QStringLiteral(".update")));
    const QString tx = writeFixture(dir.path(), update.filePath(QStringLiteral("backup")), caller.processId());
    QVERIFY(!tx.isEmpty());
    QVERIFY(stageHealthyRelease(tx));
    std::string error;
    QVERIFY(maintenance::begin(dir.path().toStdWString(), error));

    handshake::Attempt abandoned;
    const auto abandonedId = QUuid::createUuid().toString(QUuid::Id128);
    QVERIFY(abandoned.createForCaller(abandonedId.toStdWString()));
    // The disposable caller stays alive until we close its input. Use it as
    // an unsignalled waitable process before the delayed helper starts.
    HANDLE live = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(caller.processId()));
    QVERIFY(live);
    const auto expired = abandoned.waitAndDecide(live, 0);
    CloseHandle(live);
    QCOMPARE(expired, handshake::Decision::TimedOut);
    handshake::Attempt stale;
    QVERIFY(!stale.createForCaller(abandonedId.toStdWString()));

    const bool late = scenario == QStringLiteral("timeout-before-ready");
    const bool commit = scenario == QStringLiteral("commit-on-retry");
    const QString id = late ? abandonedId : QUuid::createUuid().toString(QUuid::Id128);
    handshake::Attempt retry;
    if (!late)
        QVERIFY(retry.createForCaller(id.toStdWString()));
    QProcess helper;
    helper.start(QStringLiteral(UPDATER_EXE), {QStringLiteral("--apply"), tx, id});
    QVERIFY(helper.waitForStarted());
    if (commit) {
        HANDLE child = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(helper.processId()));
        QVERIFY(child);
        const auto decision = retry.waitAndDecide(child, 15000);
        CloseHandle(child);
        QCOMPARE(decision, handshake::Decision::Committed);
    } else if (!late) {
        const auto readyName = (QStringLiteral("Local\\GameHQUpdater-") + id + QStringLiteral("-ready")).toStdWString();
        HANDLE ready = OpenEventW(SYNCHRONIZE, FALSE, readyName.c_str());
        QVERIFY(ready);
        const DWORD result = WaitForSingleObject(ready, 5000);
        CloseHandle(ready);
        QCOMPARE(result, DWORD(WAIT_OBJECT_0));
    } else {
        // The helper must stand down while the caller is still running.
        QVERIFY(helper.waitForFinished(5000));
    }
    caller.closeWriteChannel();
    QVERIFY(caller.waitForFinished(5000));
    if (helper.state() != QProcess::NotRunning)
        QVERIFY(helper.waitForFinished(5000));
    QCOMPARE(helper.exitStatus(), QProcess::NormalExit);
    if (commit) {
        QVERIFY2(helper.exitCode() == 0, helper.readAllStandardError().constData());
        QFile phase(update.filePath(QStringLiteral("transaction.phase")));
        QVERIFY(phase.open(QIODevice::ReadOnly));
        QCOMPARE(phase.readAll().trimmed(), QByteArray("healthy"));
    } else {
        QCOMPARE(helper.exitCode(), 12);
        QVERIFY(helper.readAllStandardError().contains("not committed"));
        QVERIFY(QFileInfo::exists(update.filePath(QStringLiteral("maintenance.lock"))));
        QVERIFY(!QFileInfo::exists(update.filePath(QStringLiteral("transaction.phase"))));
        QVERIFY(!QFileInfo::exists(update.filePath(QStringLiteral("staging"))));
        QVERIFY(!QFileInfo::exists(update.filePath(QStringLiteral("backup"))));
    }
}

void UpdaterTransactionTest::bindsHandoffToTheExactAuthorisingProcess()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-handoff-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString update = QDir(dir.path()).filePath(QStringLiteral(".update"));
    const QString transactionPath = writeFixture(
        dir.path(), QDir(update).filePath(QStringLiteral("backup")));
    QVERIFY(!transactionPath.isEmpty());

    const auto rewrite = [&transactionPath](auto mutate) {
        QFile file(transactionPath);
        if (!file.open(QIODevice::ReadOnly))
            return false;
        QJsonObject object = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        mutate(object);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return false;
        return file.write(QJsonDocument(object).toJson(QJsonDocument::Compact)) > 0;
    };
    const auto load = [&transactionPath](updater::Transaction &tx, std::string &error) {
        return updater::loadAndValidateTransaction(transactionPath.toStdWString(), tx, error);
    };

    // The fixture names this process with its real creation time, so the helper
    // can open exactly it.
    updater::Transaction tx;
    std::string error;
    QVERIFY2(load(tx, error), error.c_str());
    QCOMPARE(tx.schemaVersion, 2);
    QVERIFY(tx.callerCreationTime != 0);
    bool alreadyExited = false;
    void *handle = updater::openAuthorisingCaller(tx, alreadyExited, error);
    QVERIFY2(handle != nullptr, error.c_str());
    QVERIFY(!alreadyExited);
    // The handle must be the live caller, so waiting on it times out.
    QCOMPARE(WaitForSingleObject(handle, 0), static_cast<DWORD>(WAIT_TIMEOUT));
    CloseHandle(handle);

    // Same process id, wrong creation time: this is the PID-reuse case, and it
    // must never resolve to a handle.
    QVERIFY(rewrite([&](QJsonObject &object) {
        object.insert(QStringLiteral("callerCreationTime"),
                      static_cast<qint64>(tx.callerCreationTime - 1));
    }));
    updater::Transaction reused;
    QVERIFY(load(reused, error));
    QVERIFY(updater::openAuthorisingCaller(reused, alreadyExited, error) == nullptr);
    QVERIFY(!alreadyExited);
    QVERIFY(!error.empty());

    // A process id that cannot exist is reported as an exited caller, not as a
    // failure: there is nothing left that could hold files open.
    QVERIFY(rewrite([&](QJsonObject &object) {
        object.insert(QStringLiteral("callerCreationTime"),
                      static_cast<qint64>(tx.callerCreationTime));
        object.insert(QStringLiteral("callerPid"), static_cast<qint64>(0x7ffffff0));
    }));
    updater::Transaction gone;
    error.clear();
    QVERIFY2(load(gone, error), error.c_str());
    QVERIFY(updater::openAuthorisingCaller(gone, alreadyExited, error) == nullptr);
    QVERIFY(alreadyExited);

    // A missing or zero creation time is refused outright at schema 2.
    QVERIFY(rewrite([](QJsonObject &object) {
        object.remove(QStringLiteral("callerCreationTime"));
    }));
    updater::Transaction missing;
    QVERIFY(!load(missing, error));

    // Schema 1 still loads, but no mutating mode may run it.
    QVERIFY(rewrite([](QJsonObject &object) {
        object.remove(QStringLiteral("callerCreationTime"));
        object.insert(QStringLiteral("schemaVersion"), 1);
    }));
    updater::Transaction legacy;
    QVERIFY2(load(legacy, error), error.c_str());
    QCOMPARE(legacy.schemaVersion, 1);
    QVERIFY(updater::openAuthorisingCaller(legacy, alreadyExited, error) == nullptr);
    QScopedPointer<QProcess> staged(runHelper(QStringLiteral("--stage"), transactionPath, this));
    QVERIFY(staged->waitForFinished(10000));
    QVERIFY(staged->exitCode() != 0);
    QVERIFY(staged->readAllStandardError().contains("run the update again"));
    QVERIFY(!QFileInfo::exists(QDir(update).filePath(QStringLiteral("staging"))));
}

// Every case above drives updater_test_trust_fixture, which differs from the
// shipped helper in exactly one way: it links the trust library built with the
// public RFC 8032 vector key. This case closes that gap from the other side -
// the helper the release actually ships must refuse the same evidence, and must
// not even list a test key. Both binaries are built from one source list in one
// build tree, so this also keeps the packaged build directory the tested one.
void UpdaterTransactionTest::shippedHelperRefusesTestTrustMaterial()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-shipped-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString backup = QDir(dir.path()).filePath(QStringLiteral(".update/backup"));
    const QString transaction = writeFixture(dir.path(), backup);
    QVERIFY(!transaction.isEmpty());

    QProcess helper;
    helper.start(QStringLiteral(PRODUCTION_UPDATER_EXE),
                 { QStringLiteral("--dry-run"), transaction });
    QVERIFY(helper.waitForFinished(10000));
    QVERIFY(helper.exitCode() != 0);
    const QByteArray errors = helper.readAllStandardError();
    QVERIFY2(errors.contains("no trusted key signs this release manifest"), errors.constData());

    QProcess report;
    report.start(QStringLiteral(PRODUCTION_UPDATER_EXE),
                 { QStringLiteral("--release-trust-self-test") });
    QVERIFY(report.waitForFinished(10000));
    QCOMPARE(report.exitCode(), 0);
    const QByteArray table = report.readAllStandardOutput();
    QVERIFY2(table.contains("TRUST TABLE production"), table.constData());
    QVERIFY2(!table.contains("TRUSTED KEY gamehq-test-"), table.constData());
}

void UpdaterTransactionTest::rejectsReleaseSignedForNewerUpdater()
{
    // The package's own update-package.json allows this helper; only the
    // signed release manifest demands a newer one. That must still refuse,
    // and --apply must refuse before the handshake so the app keeps running.
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-signed-minimum-XXXXXX")));
    QVERIFY(dir.isValid());
    const QDir update(dir.filePath(QStringLiteral(".update")));
    const QString transaction = writeFixture(dir.path(), update.filePath(QStringLiteral("backup")));
    QVERIFY(!transaction.isEmpty());
    const QString package = update.filePath(QStringLiteral("downloads/GameHQ-9.8.7-win64-update.zip"));
    const QByteArray manifest = R"({"schemaVersion":1,"productId":"underfusion.gamehq","appVersion":"9.8.7","layoutVersion":1,"minimumUpdaterVersion":"0.6.10"})";
    QVERIFY(writeZip(package, {{"GameHQ.exe", "launcher"}, {"app/GameHQ.exe", "application"},
                               {"update-package.json", manifest}}));
    QVERIFY(syncTransactionHash(transaction, package, QStringLiteral("99.0.0")));

    updater::Transaction tx;
    std::string error;
    QVERIFY2(updater::loadAndValidateTransaction(transaction.toStdWString(), tx, error), error.c_str());
    QCOMPARE(tx.signedMinimumUpdaterVersion, std::string("99.0.0"));

    QScopedPointer<QProcess> stage(runHelper(QStringLiteral("--stage"), transaction, this));
    QVERIFY(stage->waitForFinished(10000));
    QCOMPARE(stage->exitCode(), 5);
    QVERIFY(stage->readAllStandardError().contains("requires a newer updater helper"));
    QVERIFY(!QFileInfo::exists(update.filePath(QStringLiteral("staging"))));

    // No READY/COMMIT events exist for this id: reaching the handshake would
    // report "not committed" with exit 12 instead.
    QProcess apply;
    apply.start(QStringLiteral(UPDATER_EXE),
                {QStringLiteral("--apply"), transaction, QUuid::createUuid().toString(QUuid::Id128)});
    QVERIFY(apply.waitForFinished(10000));
    QCOMPARE(apply.exitCode(), 5);
    QVERIFY(apply.readAllStandardError().contains("requires a newer updater helper"));
    QVERIFY(!QFileInfo::exists(update.filePath(QStringLiteral("staging"))));
    QVERIFY(!QFileInfo::exists(update.filePath(QStringLiteral("transaction.phase"))));

    // The same evidence signed for this helper's own version is accepted.
    const QString ownVersion = QRegularExpression(QStringLiteral("^[0-9]+\\.[0-9]+\\.[0-9]+"))
        .match(QStringLiteral(GAMEHQ_UPDATER_VERSION)).captured(0);
    QVERIFY(!ownVersion.isEmpty());
    QVERIFY(syncTransactionHash(transaction, package, ownVersion));
    QScopedPointer<QProcess> accepted(runHelper(QStringLiteral("--stage"), transaction, this));
    QVERIFY(accepted->waitForFinished(10000));
    QVERIFY2(accepted->exitCode() == 0, accepted->readAllStandardError().constData());
}

void UpdaterTransactionTest::refusesRetiredStepModes_data()
{
    QTest::addColumn<QString>("mode");
    for (const char *mode : {"--snapshot-data", "--restore-data", "--swap", "--wait-health"})
        QTest::newRow(mode) << QString::fromLatin1(mode);
}

void UpdaterTransactionTest::refusesRetiredStepModes()
{
    // These steps once ran without caller proof, phase marker or a fresh
    // package validation. Only --apply may now move program files or data.
    QFETCH(QString, mode);
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-retired-XXXXXX")));
    QVERIFY(dir.isValid());
    const QDir update(dir.filePath(QStringLiteral(".update")));
    const QString transaction = writeFixture(dir.path(), update.filePath(QStringLiteral("backup")));
    QVERIFY(!transaction.isEmpty());
    auto write = [](const QString &path, const QByteArray &data) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
    };
    auto read = [](const QString &path) { QFile f(path); f.open(QIODevice::ReadOnly); return f.readAll(); };
    QVERIFY(write(dir.filePath(QStringLiteral("GameHQ.exe")), "live launcher"));
    QVERIFY(write(update.filePath(QStringLiteral("staging/GameHQ.exe")), "unvalidated launcher"));
    QVERIFY(write(dir.filePath(QStringLiteral("gamehq-data/settings.ini")), "live data"));
    QVERIFY(write(update.filePath(QStringLiteral("data-snapshot/settings.ini")), "stale data"));

    QScopedPointer<QProcess> process(runHelper(mode, transaction, this));
    QVERIFY(process->waitForFinished(10000));
    QCOMPARE(process->exitCode(), 1);
    QVERIFY(process->readAllStandardError().contains("Usage"));
    QCOMPARE(read(dir.filePath(QStringLiteral("GameHQ.exe"))), QByteArray("live launcher"));
    QCOMPARE(read(update.filePath(QStringLiteral("staging/GameHQ.exe"))), QByteArray("unvalidated launcher"));
    QCOMPARE(read(dir.filePath(QStringLiteral("gamehq-data/settings.ini"))), QByteArray("live data"));
    QVERIFY(!QFileInfo::exists(update.filePath(QStringLiteral("backup"))));
    QVERIFY(!QFileInfo::exists(update.filePath(QStringLiteral("swap.manifest"))));
    QVERIFY(!QFileInfo::exists(update.filePath(QStringLiteral("updater.log"))));
}

void UpdaterTransactionTest::keepsPendingHelperWhenItsLaunchIsBlocked()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updater-promote-blocked-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString current = dir.filePath(QStringLiteral("GameHQUpdater.exe"));
    const QString pending = dir.filePath(QStringLiteral("GameHQUpdater.pending.exe"));
    QFile old(current); QVERIFY(old.open(QIODevice::WriteOnly)); QVERIFY(old.write("old") == 3); old.close();
    QVERIFY(QFile::copy(QStringLiteral(UPDATER_EXE), pending));

    // An exclusive reader (as an antivirus scan can be) makes CreateProcess
    // fail with a sharing violation. That says nothing about the helper.
    HANDLE exclusive = CreateFileW(pending.toStdWString().c_str(), GENERIC_READ, 0, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    QVERIFY(exclusive != INVALID_HANDLE_VALUE);
    const bool promotedWhileLocked = launcher::promotePendingUpdater(dir.path().toStdWString());
    CloseHandle(exclusive);
    QVERIFY(!promotedWhileLocked);
    QVERIFY(QFileInfo::exists(pending));
    QCOMPARE(QFileInfo(current).size(), qint64(3));

    QVERIFY(launcher::promotePendingUpdater(dir.path().toStdWString()));
    QVERIFY(!QFileInfo::exists(pending));
    QVERIFY(QFileInfo(current).size() > 3);
}

QTEST_GUILESS_MAIN(UpdaterTransactionTest)
#include "tst_updatertransaction.moc"
