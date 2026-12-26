#include "updates/UpdateDownloader.h"
#include "updates/ReleaseInfo.h"
#include "updates/UpdateFileWork.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class UpdateDownloaderTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void cancelledWorkerCannotCompleteAnotherCheck()
    {
        bool stale = false, finished = false;
        const auto cancelled = std::make_shared<std::atomic_bool>(false);
        UpdateFileWork::run(this, cancelled, [] { return 1; }, [&](int) { stale = true; });
        cancelled->store(true);
        UpdateFileWork::run(this, std::make_shared<std::atomic_bool>(false),
                            [] { return QThread::currentThread(); },
                            [&](QThread* worker) { finished = worker != thread(); });
        QTRY_VERIFY(finished);
        QVERIFY(!stale);
    }
    void parsesCommonChecksumFormats();
    void rejectsMalformedOrMismatchedChecksum();
    void rejectsCorruptedPackage();
    void aNewDownloadRemovesTheReplacedPackage();
    void detectsIncompleteReleaseAssets();
};

void UpdateDownloaderTest::detectsIncompleteReleaseAssets()
{
    ReleaseInfo release;
    release.version = QStringLiteral("1.2.3");
    QVERIFY(!release.hasCompleteUpdateAssets());
    release.zipName = QStringLiteral("GameHQ-1.2.3-win64-update.zip");
    release.zipUrl = QStringLiteral("https://example.invalid/update.zip");
    release.zipSize = 1024;
    // The sibling checksum is a human convenience and cannot make a release
    // installable on its own; the signed manifest pair is what counts.
    release.checksumUrl = QStringLiteral("https://example.invalid/update.zip.sha256");
    QVERIFY(!release.hasCompleteUpdateAssets());
    release.manifestUrl = QStringLiteral("https://example.invalid/gamehq-release.json");
    QVERIFY(!release.hasCompleteUpdateAssets()); // signature still uploading
    release.signatureUrl = QStringLiteral("https://example.invalid/gamehq-release.sig");
    QVERIFY(release.hasCompleteUpdateAssets());
    release.zipSize = 0;
    QVERIFY(!release.hasCompleteUpdateAssets());
    release.zipSize = 1024;
    release.manifestUrl.clear();
    QVERIFY(!release.hasCompleteUpdateAssets());
}

void UpdateDownloaderTest::parsesCommonChecksumFormats()
{
    const QByteArray digest(32, '\x5a');
    const QByteArray hex = digest.toHex();
    QByteArray parsed;
    QString error;

    QVERIFY(UpdateDownloader::parseChecksum(hex + "\n", "package.zip", parsed, error));
    QCOMPARE(parsed, digest);
    QVERIFY(UpdateDownloader::parseChecksum(hex.toUpper() + "  *package.zip\r\n",
                                             "package.zip", parsed, error));
    QCOMPARE(parsed, digest);
}

void UpdateDownloaderTest::rejectsMalformedOrMismatchedChecksum()
{
    const QByteArray hex = QByteArray(32, '\x01').toHex();
    QByteArray parsed;
    QString error;

    QVERIFY(!UpdateDownloader::parseChecksum("not-a-hash", "package.zip", parsed, error));
    QVERIFY(!UpdateDownloader::parseChecksum(hex + "  other.zip\n",
                                              "package.zip", parsed, error));
    QVERIFY(!UpdateDownloader::parseChecksum(hex + "\n" + hex + "\n",
                                              "package.zip", parsed, error));
}

void UpdateDownloaderTest::rejectsCorruptedPackage()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updatedownloader-XXXXXX")));
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("package.zip"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("original package"), qint64(16));
    file.close();

    const QByteArray expected = QCryptographicHash::hash("different package",
                                                         QCryptographicHash::Sha256);
    QByteArray actual;
    QString error;
    QVERIFY(!UpdateDownloader::verifyFile(path, expected, actual, error));
    QVERIFY(error.contains(QStringLiteral("rejected")));
    QVERIFY(actual != expected);
}

void UpdateDownloaderTest::aNewDownloadRemovesTheReplacedPackage()
{
    QTemporaryDir dir(QDir::current().filePath(QStringLiteral("tst-updatereplaced-XXXXXX")));
    QVERIFY(dir.isValid());
    const auto touch = [&dir](const QString &name) {
        QFile file(dir.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write("bytes") == 5;
    };
    const QString replaced = QStringLiteral("GameHQ-1.2.2-win64-update.zip");
    const QString unrelated = QStringLiteral("notes.txt");
    QVERIFY(touch(replaced));
    QVERIFY(touch(unrelated));

    UpdateDownloader downloader(dir.path(), dir.filePath(QStringLiteral("trust.json")));
    QVERIFY(QFileInfo::exists(dir.filePath(replaced)));   // kept until a newer one is requested
    ReleaseInfo release;
    release.version = QStringLiteral("1.2.3");
    release.zipName = QStringLiteral("GameHQ-1.2.3-win64-update.zip");
    // Port 9 on this machine: never answers, and the download is cancelled below.
    release.zipUrl = QStringLiteral("https://127.0.0.1:9/update.zip");
    release.manifestUrl = QStringLiteral("https://127.0.0.1:9/gamehq-release.json");
    release.signatureUrl = QStringLiteral("https://127.0.0.1:9/gamehq-release.sig");
    release.zipSize = 1024;
    downloader.start(release);
    QVERIFY(downloader.isActive());
    QVERIFY(!QFileInfo::exists(dir.filePath(replaced)));
    QVERIFY(QFileInfo::exists(dir.filePath(unrelated)));
    downloader.cancel();
}

QTEST_GUILESS_MAIN(UpdateDownloaderTest)
#include "tst_updatedownloader.moc"
