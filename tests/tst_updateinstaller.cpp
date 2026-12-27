#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include "TestReleaseSigner.h"
#include "core/UpdateLayout.h"
#include "core/UpdateMaintenance.h"
#include "core/UpdaterHandshake.h"
#include "updates/UpdateInstaller.h"
#include "updater/UpdaterTransaction.h"

#include <QElapsedTimer>
#include <QTimer>

namespace
{
// This executable, copied as GameHQUpdater.exe, plays the helper: it opens the
// handshake, reports ready only after a delay and notes what it was told. The
// "transaction" it is given holds "<caller pid> <delay ms>".
int runAsHelper(const QString &transactionPath, const QString &attemptId)
{
    handshake::Attempt attempt;
    QFile transaction(transactionPath);
    if (!attempt.openForHelper(attemptId.toStdWString()) || !transaction.open(QIODevice::ReadOnly))
        return 2;
    const QList<QByteArray> plan = transaction.readAll().split(' ');
    transaction.close();
    HANDLE caller = OpenProcess(SYNCHRONIZE, FALSE, plan.value(0).toULong());
    if (!QFile::copy(transactionPath, transactionPath + QStringLiteral(".started")))
        return 3;
    Sleep(plan.value(1).toULong());
    const bool committed = attempt.signalReadyAndAwaitCommit(caller);
    CloseHandle(caller);
    QFile outcome(transactionPath + QStringLiteral(".outcome"));
    return outcome.open(QIODevice::WriteOnly)
        && outcome.write(committed ? "committed" : "abandoned") > 0 ? 0 : 1;
}

struct HelperFixture
{
    QTemporaryDir dir{QDir::current().filePath(QStringLiteral("tst-installer-launch-XXXXXX"))};
    QString transaction = dir.filePath(QStringLiteral(".update/transaction.json"));

    // Let the helper exit, or its folder cannot be removed.
    ~HelperFixture()
    {
        (void)QTest::qWaitFor([this] {
            const QString helper = dir.filePath(QStringLiteral("GameHQUpdater.exe"));
            return !QFileInfo::exists(helper) || QFile::remove(helper);
        }, 10000);
    }
    bool prepare(int readyAfterMs) const;
    maintenance::State marker() const { return maintenance::inspect(dir.path().toStdWString()).state; }
    QByteArray outcome() const
    {
        QFile file(transaction + QStringLiteral(".outcome"));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
};

// One staging directory holding a package plus the signed manifest and
// signature that authorise it, exactly as UpdateDownloader leaves them.
struct StagedRelease
{
    QString root;
    QString downloads;
    QString data;
    QString packagePath;
    VerifiedUpdate verified;
};

QString hexSha256(const QByteArray &contents)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(contents, QCryptographicHash::Sha256).toHex());
}

bool writeFile(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

StagedRelease stageRelease(const QString &root, const QString &version,
                           const QByteArray &packageBytes, quint64 sequence = 5)
{
    StagedRelease staged;
    staged.root = root;
    staged.downloads = QString::fromStdWString(update_layout::downloadsDir(
        std::filesystem::path(root.toStdWString())).wstring());
    staged.data = QDir(root).filePath(QStringLiteral("gamehq-data"));
    QDir().mkpath(staged.downloads);
    QDir().mkpath(staged.data);

    const QString assetName = QStringLiteral("GameHQ-%1-win64-update.zip").arg(version);
    staged.packagePath = QDir(staged.downloads).filePath(assetName);
    if (!writeFile(staged.packagePath, packageBytes))
        return {};

    const QString packageHash = hexSha256(packageBytes);
    const auto manifest = test_release_signer::buildManifest(
        version.toStdString(), sequence,
        {{"update", assetName.toStdString(), static_cast<std::uint64_t>(packageBytes.size()),
          packageHash.toStdString()}});
    const std::string signature = test_release_signer::sign(manifest);

    const QString manifestPath = QDir(staged.downloads).filePath(QStringLiteral("gamehq-release.json"));
    const QString signaturePath = QDir(staged.downloads).filePath(QStringLiteral("gamehq-release.sig"));
    const QByteArray manifestBytes(reinterpret_cast<const char *>(manifest.data()),
                                   static_cast<qsizetype>(manifest.size()));
    if (!writeFile(manifestPath, manifestBytes)
        || !writeFile(signaturePath, QByteArray::fromStdString(signature) + "\n"))
        return {};

    staged.verified.packagePath = staged.packagePath;
    staged.verified.packageSha256 = QCryptographicHash::hash(packageBytes, QCryptographicHash::Sha256);
    staged.verified.version = version;
    staged.verified.manifestPath = manifestPath;
    staged.verified.signaturePath = signaturePath;
    staged.verified.manifestSha256 = hexSha256(manifestBytes);
    staged.verified.signature = QString::fromStdString(signature);
    staged.verified.keyId = QString::fromLatin1(test_release_signer::kTestKeyId);
    staged.verified.releaseSequence = sequence;
    staged.verified.artifactName = assetName;
    staged.verified.artifactSize = packageBytes.size();
    staged.verified.artifactSha256 = packageHash;
    return staged;
}

bool HelperFixture::prepare(int readyAfterMs) const
{
    std::string error;
    return dir.isValid() && QDir(dir.path()).mkpath(QStringLiteral(".update"))
        && QFile::copy(QCoreApplication::applicationFilePath(),
                       dir.filePath(QStringLiteral("GameHQUpdater.exe")))
        && writeFile(transaction, QByteArray::number(QCoreApplication::applicationPid())
                                      + ' ' + QByteArray::number(readyAfterMs))
        && maintenance::begin(dir.path().toStdWString(), error);
}
} // namespace

class UpdateInstallerTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void cancelledPreparationLeavesNoTransaction()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto staged = stageRelease(dir.path(), QStringLiteral("1.2.3"), QByteArray(2 * 1024 * 1024, 'x'));
        QVERIFY(!staged.root.isEmpty());
        std::atomic_bool cancelled{true};
        QString transactionPath, error;
        QVERIFY(!UpdateInstaller::prepareTransaction(dir.path(), staged.data, staged.verified,
                                                     transactionPath, error, &cancelled));
        QVERIFY(!QFile::exists(dir.filePath(".update/transaction.json")));
        cancelled.store(false);
        QVERIFY2(UpdateInstaller::prepareTransaction(dir.path(), staged.data, staged.verified,
                                                     transactionPath, error, &cancelled), qPrintable(error));
    }
    void writesHelperValidatedTransaction();
    void rejectsExternalOrChangedPackage();
    void rejectsExtractionStagingPackage();
    void rejectsUnsignedOrMismatchedManifest();
    void helperRejectsTamperedEvidence();
    void aSlowHelperLeavesTheWindowResponsive();
    void anAbandonedLaunchEndsAtOnce();
    void aFailedLaunchReportsAndClearsTheMarker();
};

void UpdateInstallerTest::writesHelperValidatedTransaction()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-installer-XXXXXX")));
    QVERIFY(dir.isValid());
    const StagedRelease staged = stageRelease(dir.path(), QStringLiteral("1.2.3"),
                                              QByteArrayLiteral("verified package"));
    QVERIFY(!staged.root.isEmpty());

    QString transactionPath;
    QString error;
    QVERIFY2(UpdateInstaller::prepareTransaction(dir.path(), staged.data, staged.verified,
                                                 transactionPath, error), qPrintable(error));

    updater::Transaction tx;
    std::string helperError;
    QVERIFY2(updater::loadAndValidateTransaction(transactionPath.toStdWString(), tx, helperError),
             helperError.c_str());
    QCOMPARE(QString::fromStdString(tx.expectedVersion), QStringLiteral("1.2.3"));
    QCOMPARE(QString::fromStdWString(tx.dataDir.wstring()), QDir::toNativeSeparators(staged.data));
    // The signed evidence must survive the round trip.
    QCOMPARE(QString::fromStdString(tx.releaseKeyId), staged.verified.keyId);
    QCOMPARE(tx.releaseSequence, staged.verified.releaseSequence);
    QCOMPARE(QString::fromStdString(tx.artifactSha256), staged.verified.artifactSha256);
    QCOMPARE(tx.artifactSize, staged.verified.artifactSize);
    QVERIFY(updater::verifyReleaseAuthorisation(tx, helperError));
}

void UpdateInstallerTest::rejectsExternalOrChangedPackage()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-installer-reject-XXXXXX")));
    QVERIFY(dir.isValid());
    const StagedRelease staged = stageRelease(dir.path(), QStringLiteral("1.2.3"),
                                              QByteArrayLiteral("bytes"));
    QVERIFY(!staged.root.isEmpty());
    QString transactionPath;
    QString error;

    // A package outside the staging directory is never installable.
    const QString outside = QDir(dir.path()).filePath(QStringLiteral("outside.zip"));
    QVERIFY(writeFile(outside, QByteArrayLiteral("bytes")));
    VerifiedUpdate external = staged.verified;
    external.packagePath = outside;
    QVERIFY(!UpdateInstaller::prepareTransaction(dir.path(), staged.data, external,
                                                 transactionPath, error));

    // The staged bytes changed after verification.
    VerifiedUpdate changed = staged.verified;
    changed.packageSha256 = QByteArray(32, '\0');
    QVERIFY(!UpdateInstaller::prepareTransaction(dir.path(), staged.data, changed,
                                                 transactionPath, error));
    QVERIFY(error.contains(QStringLiteral("changed")));

    // Incomplete evidence is refused before anything is written.
    VerifiedUpdate incomplete = staged.verified;
    incomplete.keyId.clear();
    QVERIFY(!UpdateInstaller::prepareTransaction(dir.path(), staged.data, incomplete,
                                                 transactionPath, error));
}

void UpdateInstallerTest::rejectsExtractionStagingPackage()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-installer-staging-XXXXXX")));
    QVERIFY(dir.isValid());
    const StagedRelease staged = stageRelease(dir.path(), QStringLiteral("1.2.3"),
                                              QByteArrayLiteral("signed package bytes"));
    QVERIFY(!staged.root.isEmpty());
    QString transactionPath;
    QString error;

    // The extraction staging folder is the helper's unpack target, never a
    // download location: packages copied there must not be installable.
    const QString extraction = QString::fromStdWString(update_layout::stagingDir(
        std::filesystem::path(dir.path().toStdWString())).wstring());
    QVERIFY(QDir().mkpath(extraction));
    const QString stagedPackage = QDir(extraction).filePath(
        QStringLiteral("GameHQ-1.2.3-win64-update.zip"));
    const QString stagedManifest = QDir(extraction).filePath(QStringLiteral("gamehq-release.json"));
    const QString stagedSignature = QDir(extraction).filePath(QStringLiteral("gamehq-release.sig"));
    QVERIFY(QFile::copy(staged.packagePath, stagedPackage));
    QVERIFY(QFile::copy(staged.verified.manifestPath, stagedManifest));
    QVERIFY(QFile::copy(staged.verified.signaturePath, stagedSignature));
    VerifiedUpdate inExtraction = staged.verified;
    inExtraction.packagePath = stagedPackage;
    inExtraction.manifestPath = stagedManifest;
    inExtraction.signaturePath = stagedSignature;
    QVERIFY(!UpdateInstaller::prepareTransaction(dir.path(), staged.data, inExtraction,
                                                 transactionPath, error));
    QVERIFY(error.contains(QStringLiteral("staging")));
    QVERIFY(!QFile::exists(dir.filePath(QStringLiteral(".update/transaction.json"))));

    // The same package in the intended downloads folder is accepted.
    QVERIFY2(UpdateInstaller::prepareTransaction(dir.path(), staged.data, staged.verified,
                                                 transactionPath, error), qPrintable(error));
}

void UpdateInstallerTest::rejectsUnsignedOrMismatchedManifest()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-installer-manifest-XXXXXX")));
    QVERIFY(dir.isValid());
    const StagedRelease staged = stageRelease(dir.path(), QStringLiteral("1.2.3"),
                                              QByteArrayLiteral("payload"));
    QVERIFY(!staged.root.isEmpty());
    QString transactionPath;
    QString error;

    // A manifest that lives outside the staging directory cannot be evidence.
    const QString foreignManifest = QDir(dir.path()).filePath(QStringLiteral("gamehq-release.json"));
    QVERIFY(QFile::copy(staged.verified.manifestPath, foreignManifest));
    VerifiedUpdate outsideManifest = staged.verified;
    outsideManifest.manifestPath = foreignManifest;
    QVERIFY(!UpdateInstaller::prepareTransaction(dir.path(), staged.data, outsideManifest,
                                                 transactionPath, error));

    // Artifact metadata that disagrees with the file on disk.
    VerifiedUpdate wrongSize = staged.verified;
    wrongSize.artifactSize = staged.verified.artifactSize + 1;
    QVERIFY(!UpdateInstaller::prepareTransaction(dir.path(), staged.data, wrongSize,
                                                 transactionPath, error));

    VerifiedUpdate wrongName = staged.verified;
    wrongName.artifactName = QStringLiteral("GameHQ-9.9.9-win64-update.zip");
    QVERIFY(!UpdateInstaller::prepareTransaction(dir.path(), staged.data, wrongName,
                                                 transactionPath, error));
}

void UpdateInstallerTest::helperRejectsTamperedEvidence()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-installer-helper-XXXXXX")));
    QVERIFY(dir.isValid());
    const StagedRelease staged = stageRelease(dir.path(), QStringLiteral("1.2.3"),
                                              QByteArrayLiteral("real payload"));
    QVERIFY(!staged.root.isEmpty());
    QString transactionPath;
    QString error;
    QVERIFY2(UpdateInstaller::prepareTransaction(dir.path(), staged.data, staged.verified,
                                                 transactionPath, error), qPrintable(error));

    updater::Transaction tx;
    std::string helperError;
    QVERIFY(updater::loadAndValidateTransaction(transactionPath.toStdWString(), tx, helperError));

    // Swapping the archive after the transaction was written must be caught by
    // the helper's own re-verification, not only by the app.
    QVERIFY(writeFile(staged.packagePath, QByteArrayLiteral("attacker payload")));
    QVERIFY(!updater::verifyReleaseAuthorisation(tx, helperError));

    // Flipping one manifest byte breaks the signature.
    QVERIFY(writeFile(staged.packagePath, QByteArrayLiteral("real payload")));
    QFile manifest(staged.verified.manifestPath);
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    QByteArray bytes = manifest.readAll();
    manifest.close();
    QByteArray tampered = bytes;
    tampered[10] = tampered[10] ^ 0x01;
    QVERIFY(writeFile(staged.verified.manifestPath, tampered));
    QVERIFY(!updater::verifyReleaseAuthorisation(tx, helperError));

    // Replacing the signature with a well-formed but wrong one is rejected too.
    QVERIFY(writeFile(staged.verified.manifestPath, bytes));
    QVERIFY(updater::verifyReleaseAuthorisation(tx, helperError));
    const auto otherManifest = test_release_signer::buildManifest(
        "1.2.3", 6,
        {{"update", "GameHQ-1.2.3-win64-update.zip", 12, std::string(64, 'a')}});
    QVERIFY(writeFile(staged.verified.signaturePath,
                      QByteArray::fromStdString(test_release_signer::sign(otherManifest))));
    QVERIFY(!updater::verifyReleaseAuthorisation(tx, helperError));
}

void UpdateInstallerTest::aSlowHelperLeavesTheWindowResponsive()
{
    HelperFixture fixture;
    QVERIFY(fixture.prepare(1500));

    QElapsedTimer sinceBeat;
    qint64 longestGap = 0;
    QTimer heartbeat;
    connect(&heartbeat, &QTimer::timeout, this, [&] {
        longestGap = qMax(longestGap, sinceBeat.restart());
    });
    sinceBeat.start();
    heartbeat.start(20);

    int answers = 0;
    bool launched = false;
    QString error;
    UpdateInstaller::launchPreparedAsync(this, std::make_shared<std::atomic_bool>(false),
                                         fixture.dir.path(), fixture.transaction,
                                         [&](bool ok, const QString &reason) {
        ++answers;
        launched = ok;
        error = reason;
    });
    QCOMPARE(answers, 0);
    QTRY_COMPARE_WITH_TIMEOUT(answers, 1, 14000);
    longestGap = qMax(longestGap, sinceBeat.elapsed());
    QVERIFY2(launched, qPrintable(error));
    // Far below the 1.5 s the helper needed, with room for a loaded machine.
    QVERIFY2(longestGap < 1000, qPrintable(QStringLiteral("%1 ms").arg(longestGap)));
    QTRY_COMPARE(fixture.outcome(), QByteArray("committed"));
    QCOMPARE(fixture.marker(), maintenance::State::Active);   // the helper owns it now
}

void UpdateInstallerTest::anAbandonedLaunchEndsAtOnce()
{
    HelperFixture fixture;
    QVERIFY(fixture.prepare(4000));
    const auto cancelled = std::make_shared<std::atomic_bool>(false);
    bool answered = false;
    UpdateInstaller::launchPreparedAsync(this, cancelled, fixture.dir.path(), fixture.transaction,
                                         [&](bool, const QString &) { answered = true; });
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(fixture.transaction + QStringLiteral(".started")), 14000);
    QCOMPARE(fixture.marker(), maintenance::State::Active);
    cancelled->store(true);
    QTRY_COMPARE_WITH_TIMEOUT(fixture.marker(), maintenance::State::Inactive, 2000);
    QCOMPARE(fixture.outcome(), QByteArray());   // the helper was still starting
    QTRY_COMPARE_WITH_TIMEOUT(fixture.outcome(), QByteArray("abandoned"), 15000);
    QVERIFY(!answered);
}

void UpdateInstallerTest::aFailedLaunchReportsAndClearsTheMarker()
{
    HelperFixture fixture;
    QVERIFY(fixture.prepare(0));
    QVERIFY(QFile::remove(fixture.dir.filePath(QStringLiteral("GameHQUpdater.exe"))));
    QString error;
    bool launched = true;
    UpdateInstaller::launchPreparedAsync(this, std::make_shared<std::atomic_bool>(false),
                                         fixture.dir.path(), fixture.transaction,
                                         [&](bool ok, const QString &reason) {
        launched = ok;
        error = reason;
        QCOMPARE(fixture.marker(), maintenance::State::Inactive);
    });
    QTRY_VERIFY(!launched);
    QVERIFY(error.contains(QStringLiteral("GameHQUpdater.exe")));
}

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    const QStringList arguments = app.arguments();
    if (arguments.size() == 4 && arguments.at(1) == QStringLiteral("--apply"))
        return runAsHelper(arguments.at(2), arguments.at(3));
    UpdateInstallerTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_updateinstaller.moc"
