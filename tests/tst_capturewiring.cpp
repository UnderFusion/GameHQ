#include "app/CaptureWiring.h"
#include "capture/CapturePublisher.h"
#include "core/MediaIdentity.h"
#include <QScopeGuard>
#include "capture/FramePumpService.h"
#include "capture/ScreenshotService.h"
#include "config/CaptureLocations.h"
#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"
#include "config/StartupManager.h"
#include "localization/LanguageManager.h"
#include "localization/LocaleRegistry.h"
#include "notify/NotificationCenter.h"
#include "sound/SoundEngine.h"
#include "storage/CaptureDatabase.h"
#include "storage/CaptureScanner.h"
#include "ui/AppController.h"
#include "ui/GalleryModel.h"

#include <QFile>
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QImage>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <memory>
#include <windows.h>

// The real App capture wiring, controller, library, screenshot encoder and
// notification centre. Only the edges are replaced: the test answers for the
// game window and the replay exporter through FramePumpService's own signals,
// sounds are recorded instead of played (the SoundEngine below is linked in
// place of the real one), and without a QML engine no toast window exists.
namespace {
QStringList playedSounds;
const QString kGame = QStringLiteral("Test Game");
const QString kExe = QStringLiteral("C:/GameHQ-test-missing/game.exe");
}

SoundEngine::SoundEngine(ConfigManager* config, QObject* parent) : QObject(parent), m_config(config) {}
void SoundEngine::play(const QString& event) { playedSounds.append(event); }
void SoundEngine::handleStatus(const QString&, QSoundEffect*) {}

class CaptureWiringTest : public QObject
{
    Q_OBJECT

    // Same members, order and late construction of sounds and toasts as App.
    struct Harness
    {
        QTemporaryDir dir;
        std::unique_ptr<ConfigManager> config;
        LocaleRegistry locales;
        LanguageManager languages{&locales};
        std::unique_ptr<CaptureLocations> locations;
        StartupManager startup;
        std::unique_ptr<CaptureDatabase> db;
        std::unique_ptr<CaptureScanner> scanner;
        std::unique_ptr<GalleryModel> gallery;
        std::unique_ptr<GalleryModel> overlayGallery;
        std::unique_ptr<AppController> controller;
        std::unique_ptr<SoundEngine> sounds;
        std::unique_ptr<ScreenshotService> screenshots;
        std::unique_ptr<FramePumpService> framePump;
        std::unique_ptr<NotificationCenter> notify;
        std::unique_ptr<CaptureWiring> wiring;

        bool open()
        {
            playedSounds.clear();
            if (!dir.isValid())
                return false;
            config = std::make_unique<ConfigManager>(dir.filePath("config.json"));
            config->setValue(ConfigKeys::StorageScreenshotsRoot, dir.filePath("shots"));
            config->setValue(ConfigKeys::StorageClipsRoot, dir.filePath("clips"));
            config->setValue(ConfigKeys::ReplayAuto, false);
            locations = std::make_unique<CaptureLocations>(config.get());
            db = std::make_unique<CaptureDatabase>(dir.filePath("gamehq.db"));
            if (!db->open())
                return false;
            scanner = std::make_unique<CaptureScanner>(db.get(), locations.get(),
                                                       dir.filePath("thumbs"));
            gallery = std::make_unique<GalleryModel>(db.get());
            overlayGallery = std::make_unique<GalleryModel>(db.get());
            controller = std::make_unique<AppController>(
                db.get(), scanner.get(), gallery.get(), overlayGallery.get(), config.get(),
                locations.get(), &startup, &languages);
            wiring = std::make_unique<CaptureWiring>(config, locations, controller, sounds, notify,
                                                     screenshots, framePump, nullptr);
            wiring->wireCaptureFeedback();
            // The pump must not look at the windows of the PC running the test.
            for (QTimer* timer : framePump->findChildren<QTimer*>())
                timer->stop();
            if (!QObject::disconnect(screenshots.get(), &ScreenshotService::windowCaptureRequested,
                                     framePump.get(), &FramePumpService::captureWindowScreenshot))
                return false;
            sounds = std::make_unique<SoundEngine>(config.get());
            notify = std::make_unique<NotificationCenter>(nullptr);
            notify->setVisibleLimit(4);
            return true;
        }

        QVariant toast(ToastModel::Role role) const
        {
            QAbstractItemModel* model = notify->visibleToasts();
            return model->data(model->index(0, 0), role);
        }
        int toasts() const { return notify->visibleToasts()->rowCount(); }

        QString writeFile(const QString& name) const
        {
            const QString path = dir.filePath(name);
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write("media") == 5 ? path : QString();
        }

        // Straight into the library: a commit would start a thumbnail job that
        // briefly holds the file these deletes work on.
        QString addCapture(const QString& name, const QString& source)
        {
            const QString path = writeFile(name);
            db->insertCapture(path, "screenshot", kGame, "2026-09-06T10:00:00", source);
            gallery->refresh();
            return path;
        }
    };

    static CaptureRequest request() { return CaptureRequest::create(CaptureRequest::Source::Ui); }

private slots:
    void restoredClipIsManagedOnce()
    {
        Harness h;
        QVERIFY(h.open());
        QVERIFY(QDir().mkpath(h.dir.filePath("clips/Recovered/Clips")));
        const auto path = h.writeFile("clips/Recovered/Clips/test.mp4.part");
        QVERIFY(!path.isEmpty());
        QFile log(h.dir.filePath("pending.journal"));
        CapturePublisher::setOwnershipJournal(log.fileName());
        const auto reset = qScopeGuard([] { CapturePublisher::setOwnershipJournal({}); });
        QVERIFY(log.open(QIODevice::WriteOnly));
        log.write(path.toUtf8() + '|' + MediaIdentity::snapshot(path).toUtf8() + '\n');
        log.close();
        QCOMPARE(h.framePump->recoverClips(true), 1);
        QCOMPARE(h.framePump->recoverClips(true), 0);
        QTRY_COMPARE(h.gallery->rowCount(), 1);
        const auto row = *h.gallery->record(0);
        QCOMPARE(row.source, QStringLiteral("GameHQ"));
        QCOMPARE(row.gameName, QStringLiteral("Recovered"));
        QCOMPARE(row.type, QStringLiteral("video"));
        QCOMPARE(row.filePath, path.chopped(5));
        QCOMPARE(h.toasts(), 0);
    }

    // The page asks for a recovery count while the drive is slow: the request
    // must return at once, the answer must be queued, and it must carry the
    // folder and generation it was made for.
    void recoverableScanIsOffThreadAndTagged()
    {
        Harness h;
        QVERIFY(h.open());
        QVERIFY(QDir().mkpath(h.dir.filePath("clips/Recovered/Clips")));
        const auto path = h.writeFile("clips/Recovered/Clips/test.mp4.part");
        QVERIFY(!path.isEmpty());
        QFile log(h.dir.filePath("pending.journal"));
        CapturePublisher::setOwnershipJournal(log.fileName());
        const auto reset = qScopeGuard([] { CapturePublisher::setOwnershipJournal({}); });
        QVERIFY(log.open(QIODevice::WriteOnly));
        log.write(path.toUtf8() + '|' + MediaIdentity::snapshot(path).toUtf8() + '\n');
        // Delayed fake disk: thousands of stale records the scan has to probe
        // and reject one by one while the GUI thread stays free.
        for (int i = 0; i < 4000; ++i) {
            const QString missing =
                h.dir.filePath(QStringLiteral("clips/Glacier/Clips/missing%1.mp4.part").arg(i));
            log.write(missing.toUtf8() + "|0123456789abcdef\n");
        }
        log.close();

        QSignalSpy answers(h.framePump.get(), &FramePumpService::recoverableClipsScanned);
        QElapsedTimer callClock;
        callClock.start();
        const quint64 generation = h.framePump->scanRecoverableClips();
        const qint64 callMs = callClock.elapsed();
        QVERIFY(generation != 0);
        qInfo() << "Recovery discovery dispatch (ms)" << callMs;
        QVERIFY2(answers.isEmpty(), "recovery discovery ran on the calling thread");

        int ticks = 0;
        QTimer ticker;
        QObject::connect(&ticker, &QTimer::timeout, [&ticks] { ++ticks; });
        ticker.start(0);
        QTRY_COMPARE_WITH_TIMEOUT(answers.count(), 1, 10000);
        ticker.stop();
        QVERIFY2(ticks > 0, "event loop stalled while the disk was probed");
        QTest::qWait(20);
        QCOMPARE(answers.count(), 1);   // exactly one answer per request
        QCOMPARE(answers.at(0).at(0).toInt(), 1);
        QCOMPARE(answers.at(0).at(1).toString(),
                 QDir::toNativeSeparators(h.locations->clipsBaseRoot()));
        QCOMPARE(answers.at(0).at(2).toULongLong(), generation);

        // The user-confirmed restore stays synchronous and clears the count.
        QCOMPARE(h.framePump->recoverClips(true), 1);
        const quint64 afterRestore = h.framePump->scanRecoverableClips();
        QVERIFY(afterRestore > generation);
        QTRY_COMPARE_WITH_TIMEOUT(answers.count(), 2, 10000);
        QCOMPARE(answers.at(1).at(0).toInt(), 0);
        QCOMPARE(answers.at(1).at(2).toULongLong(), afterRestore);
    }

    // Switching the clips folder while a slow discovery is still running: the
    // answer for the old folder must not become the count of the new one.
    void recoverableScanDropsAnswerFromOldFolder()
    {
        Harness h;
        QVERIFY(h.open());
        QVERIFY(QDir().mkpath(h.dir.filePath("clips/Recovered/Clips")));
        const auto path = h.writeFile("clips/Recovered/Clips/test.mp4.part");
        QVERIFY(!path.isEmpty());
        QFile log(h.dir.filePath("pending.journal"));
        CapturePublisher::setOwnershipJournal(log.fileName());
        const auto reset = qScopeGuard([] { CapturePublisher::setOwnershipJournal({}); });
        QVERIFY(log.open(QIODevice::WriteOnly));
        log.write(path.toUtf8() + '|' + MediaIdentity::snapshot(path).toUtf8() + '\n');
        log.close();

        QSignalSpy answers(h.framePump.get(), &FramePumpService::recoverableClipsScanned);
        const quint64 first = h.framePump->scanRecoverableClips();
        QVERIFY(first != 0);
        const QString elsewhere = h.dir.filePath("elsewhere");
        QVERIFY(QDir().mkpath(elsewhere));
        h.config->setValue(ConfigKeys::StorageClipsRoot, elsewhere);
        QCOMPARE(h.locations->clipsBaseRoot(), QDir::cleanPath(elsewhere));
        const quint64 second = h.framePump->scanRecoverableClips();
        QVERIFY(second > first);

        QTRY_COMPARE_WITH_TIMEOUT(answers.count(), 1, 10000);
        QTest::qWait(50);
        QCOMPARE(answers.count(), 1);   // the old folder's count never arrives
        QCOMPARE(answers.at(0).at(0).toInt(), 0);
        QCOMPARE(answers.at(0).at(1).toString(),
                 QDir::toNativeSeparators(h.locations->clipsBaseRoot()));
        QCOMPARE(answers.at(0).at(2).toULongLong(), second);

        // Exit in progress: no new discovery and no answer.
        h.framePump->shutdownForExit();
        QCOMPARE(h.framePump->scanRecoverableClips(), 0);
    }

    void screenshotReachesLibraryToastAndSound()
    {
        Harness h;
        QVERIFY(h.open());
        QImage frame(64, 48, QImage::Format_RGB32);
        frame.fill(Qt::blue);
        connect(h.screenshots.get(), &ScreenshotService::windowCaptureRequested, h.framePump.get(),
                [&](quint64 id) { emit h.framePump->windowScreenshotReady(frame, kGame, kExe, id); });

        h.screenshots->capture(request());
        QCOMPARE(h.toasts(), 1);
        QCOMPARE(h.toast(ToastModel::Title).toString(), QStringLiteral("Capture request received"));
        QCOMPARE(playedSounds, QStringList({"capture_accepted", "screenshot"}));

        QTRY_COMPARE(h.gallery->rowCount(), 1);
        const CaptureRecord row = *h.gallery->record(0);
        QCOMPARE(row.type, QStringLiteral("screenshot"));
        QCOMPARE(row.gameName, kGame);
        QCOMPARE(row.source, QStringLiteral("GameHQ"));
        QVERIFY(QFile::exists(row.filePath));
        QVERIFY(h.db->isListed(row.filePath));
        // The receipt card itself turns into the outcome.
        QCOMPARE(h.toasts(), 1);
        QCOMPARE(h.toast(ToastModel::Title).toString(), QStringLiteral("Screenshot saved"));
        QCOMPARE(h.toast(ToastModel::Body).toString(), kGame);
        QCOMPARE(h.toast(ToastModel::Kind).toString(), QStringLiteral("success"));
        QCOMPARE(playedSounds, QStringList({"capture_accepted", "screenshot"}));
    }

    // Screenshots taken while the library is being scanned: the scan meets the
    // new files on disk, some before and some after GameHQ registers them. Each
    // is listed once, with the game it was taken in, and confirmed once.
    void screenshotsDuringALibraryScanAreListedAndConfirmedOnce()
    {
        constexpr int kOld = 150, kShots = 6;
        Harness h;
        QVERIFY(h.open());
        QImage old(640, 360, QImage::Format_RGB32);
        old.fill(Qt::darkGreen);
        QVERIFY(QDir().mkpath(h.dir.filePath("shots/Old Game/Screenshots")));
        for (int i = 0; i < kOld; ++i)
            QVERIFY(old.save(h.dir.filePath(QStringLiteral("shots/Old Game/Screenshots/old%1.png").arg(i))));
        QImage frame(64, 48, QImage::Format_RGB32);
        frame.fill(Qt::blue);
        connect(h.screenshots.get(), &ScreenshotService::windowCaptureRequested, h.framePump.get(),
                [&](quint64 id) { emit h.framePump->windowScreenshotReady(frame, kGame, kExe, id); });
        // Scan after scan until the last screenshot is saved.
        bool scanning = true;
        int scans = 0;
        connect(h.scanner.get(), &CaptureScanner::scanFinished, h.scanner.get(), [&] {
            ++scans;
            if (scanning)
                h.scanner->scanAllAsync();
        });
        QSignalSpy cards(h.notify->visibleToasts(), &QAbstractItemModel::rowsInserted);
        const auto shots = [&] {
            int listed = 0;
            for (int row = 0; row < h.gallery->rowCount(); ++row)
                listed += h.gallery->record(row)->gameName == kGame;
            return listed;
        };
        h.scanner->scanAllAsync();
        for (int i = 1; i <= kShots; ++i) {
            QVERIFY(h.scanner->scanInProgress());
            h.screenshots->capture(request());
            QTRY_COMPARE_WITH_TIMEOUT(shots(), i, 20000);
            QTRY_COMPARE(cards.count(), i);
            QCOMPARE(h.toast(ToastModel::Title).toString(), QStringLiteral("Screenshot saved"));
        }
        scanning = false;
        QTRY_VERIFY_WITH_TIMEOUT(!h.scanner->scanInProgress(), 30000);
        h.scanner->scanAllAsync();   // and once more with every file settled
        QTRY_VERIFY_WITH_TIMEOUT(!h.scanner->scanInProgress(), 30000);
        qInfo() << "library scans meanwhile:" << scans;
        QCOMPARE(h.gallery->rowCount(), kOld + kShots);
        QCOMPARE(shots(), kShots);
        QCOMPARE(cards.count(), kShots);
        QCOMPARE(playedSounds.count(QStringLiteral("screenshot")), kShots);
        QSet<QString> files;
        for (int row = 0; row < h.gallery->rowCount(); ++row)
            files.insert(h.gallery->record(row)->filePath.toLower());
        QCOMPARE(files.size(), qsizetype(kOld + kShots));
    }

    void screenshotFailureIsReportedOnce()
    {
        Harness h;
        QVERIFY(h.open());
        connect(h.screenshots.get(), &ScreenshotService::windowCaptureRequested, h.framePump.get(),
                [&](quint64 id) {
                    emit h.framePump->windowScreenshotFailed(QStringLiteral("no frame"), id);
                    emit h.framePump->windowScreenshotFailed(QStringLiteral("again"), id);
                });
        h.screenshots->capture(request());
        QCOMPARE(h.gallery->rowCount(), 0);
        QCOMPARE(h.toasts(), 1);
        QCOMPARE(h.toast(ToastModel::Title).toString(), QStringLiteral("Screenshot failed"));
        QCOMPARE(h.toast(ToastModel::Body).toString(), QStringLiteral("no frame"));
        QCOMPARE(playedSounds, QStringList({"capture_accepted", "error"}));
    }

    void replayReachesLibraryToastAndSound()
    {
        Harness h;
        QVERIFY(h.open());
        const QString clip = h.writeFile("clip.mp4");
        const QString thumb = h.writeFile("clip.jpg");
        QVERIFY(!clip.isEmpty() && !thumb.isEmpty());
        const CaptureRequest press = request();

        emit h.framePump->requestAccepted(press, CaptureRequest::Kind::Replay);
        QCOMPARE(h.toast(ToastModel::Title).toString(), QStringLiteral("Replay save requested"));
        emit h.framePump->clipSaved(clip, kGame, thumb, kExe, press.id);

        QCOMPARE(h.gallery->rowCount(), 1);
        const CaptureRecord row = *h.gallery->record(0);
        QCOMPARE(row.filePath, clip);
        QCOMPARE(row.type, QStringLiteral("video"));
        QCOMPARE(row.gameName, kGame);
        QCOMPARE(row.source, QStringLiteral("GameHQ"));
        QCOMPARE(row.thumbnailPath, thumb);
        QCOMPARE(h.toasts(), 1);
        QCOMPARE(h.toast(ToastModel::Title).toString(), QStringLiteral("Replay saved"));
        QCOMPARE(h.toast(ToastModel::Kind).toString(), QStringLiteral("success"));
        QVERIFY(h.toast(ToastModel::Video).toBool());
        QCOMPARE(playedSounds, QStringList({"capture_accepted", "replay_saved"}));
    }

    // The real saveReplay() refuses before it looks at any window.
    void refusedReplayIsReported()
    {
        Harness h;
        QVERIFY(h.open());
        h.framePump->prepareForUpdate();
        h.framePump->saveReplay(request());
        QCOMPARE(h.gallery->rowCount(), 0);
        QCOMPARE(h.toasts(), 1);
        QCOMPARE(h.toast(ToastModel::Title).toString(), QStringLiteral("Replay failed"));
        QCOMPARE(h.toast(ToastModel::Kind).toString(), QStringLiteral("error"));
        QCOMPARE(playedSounds, QStringList({"capture_accepted", "error"}));
    }

    // The media is already gone, so nothing lands in the PC's Recycle Bin.
    void deleteRemovesTheRowSilently()
    {
        Harness h;
        QVERIFY(h.open());
        const QString path = h.addCapture("shot.png", "GameHQ");
        QCOMPARE(h.gallery->rowCount(), 1);
        QVERIFY(QFile::remove(path));

        h.controller->deleteCapture(0);
        QCOMPARE(h.gallery->rowCount(), 0);
        QVERIFY(!h.db->isListed(path));
        QCOMPARE(h.toasts(), 0);
        QVERIFY(playedSounds.isEmpty());
    }

    void failedDeleteKeepsTheRowAndSaysSo()
    {
        Harness h;
        QVERIFY(h.open());
        const QString path = h.addCapture("shot.png", "GameHQ");
        // In use by another program: no delete sharing, so the move fails.
        const HANDLE inUse = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
                                         FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(inUse != INVALID_HANDLE_VALUE);
        QCOMPARE(h.gallery->rowCount(), 1);
        h.controller->deleteCapture(0);
        CloseHandle(inUse);

        QVERIFY(QFile::exists(path));
        QCOMPARE(h.gallery->rowCount(), 1);
        QVERIFY(h.db->isListed(path));
        QCOMPARE(h.toasts(), 1);
        QCOMPARE(h.toast(ToastModel::Title).toString(), QStringLiteral("Couldn't delete"));
        QVERIFY(h.toast(ToastModel::Body).toString().contains("in use by another program"));
        QCOMPARE(playedSounds, QStringList({"error"}));
    }

    void importedOriginalIsKeptAndSaysSo()
    {
        Harness h;
        QVERIFY(h.open());
        const QString path = h.addCapture("import.png", "Imported");
        QCOMPARE(h.gallery->rowCount(), 1);
        h.controller->deleteConfirmedCaptures(h.gallery->deletionTargets({0}));
        QTRY_COMPARE(h.toasts(), 1);
        QVERIFY(QFile::exists(path));
        QVERIFY(h.db->isListed(path));
        QCOMPARE(h.toast(ToastModel::Title).toString(), QStringLiteral("Couldn't delete"));
        QVERIFY(h.toast(ToastModel::Body).toString().contains("watched folder"));
        QCOMPARE(playedSounds, QStringList({"error"}));
    }
};

QTEST_MAIN(CaptureWiringTest)
#include "tst_capturewiring.moc"
