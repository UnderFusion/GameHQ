#include "capture/CapturePublisher.h"
#include "core/MediaIdentity.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>

#include <atomic>

// A screenshot used to be named with an exists()-then-write test and encoded
// straight to that final name. Two encoder threads finishing inside the same
// second could therefore be handed the same path, and any interrupted encode
// left a truncated image sitting where the scanner indexes captures.
class TestCapturePublisher : public QObject
{
    Q_OBJECT

private slots:
    void missingFolderStopsReservation()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("^Capture: reservation failed in")));
        QVERIFY(!CapturePublisher::reserve(dir.filePath("missing"), "yyyy", ".png").isValid());
    }
    void parallelReservationsNeverShareAName()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        // More contenders than the two real encoder threads, all inside one
        // timestamp tick, which is exactly the case the old check lost. Keep
        // this bounded: Windows CI runners may refuse a 32-thread burst before
        // the test reaches the code it is meant to exercise.
        constexpr int kThreads = 8;
        QVector<CapturePublisher::Reservation> results(kThreads);
        std::atomic_int ready{0};
        QThreadPool pool;
        pool.setMaxThreadCount(kThreads);
        for (int i = 0; i < kThreads; ++i) {
            pool.start([&, i]() {
                // Line the workers up so they reserve at the same moment, but
                // never wait forever if the pool hands out fewer threads.
                ++ready;
                QElapsedTimer waited;
                waited.start();
                while (ready.load() < kThreads && waited.elapsed() < 2000) { }
                results[i] = CapturePublisher::reserve(dir.path(),
                                                       QStringLiteral("yyyy-MM-dd_HH-mm-ss"),
                                                       QStringLiteral(".png"));
            });
        }
        QVERIFY(pool.waitForDone(30000));

        QSet<QString> finals;
        QSet<QString> pendings;
        for (const CapturePublisher::Reservation& reservation : results) {
            QVERIFY(reservation.isValid());
            QVERIFY(QFileInfo::exists(reservation.pendingPath));
            finals.insert(reservation.finalPath);
            pendings.insert(reservation.pendingPath);
        }
        QCOMPARE(finals.size(), qsizetype(kThreads));
        QCOMPARE(pendings.size(), qsizetype(kThreads));
    }

    void anUnfinishedCaptureIsNeverVisibleUnderItsFinalName()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const CapturePublisher::Reservation reservation = CapturePublisher::reserve(
            dir.path(), QStringLiteral("yyyy-MM-dd_HH-mm-ss"), QStringLiteral(".png"));
        QVERIFY(reservation.isValid());
        // Half-written: bytes on disk, but nothing under the final name.
        {
            QFile pending(reservation.pendingPath);
            QVERIFY(pending.open(QIODevice::WriteOnly));
            QCOMPARE(pending.write("partial-image-bytes"), 19);
        }
        QVERIFY(!QFileInfo::exists(reservation.finalPath));
        // And the reserved name really is reserved.
        QVERIFY(reservation.pendingPath.endsWith(CapturePublisher::kPendingSuffix));

        QString error;
        QVERIFY2(CapturePublisher::publish(reservation, &error), qPrintable(error));
        QVERIFY(QFileInfo::exists(reservation.finalPath));
        QVERIFY(!QFileInfo::exists(reservation.pendingPath));
        QCOMPARE(QFileInfo(reservation.finalPath).size(), qint64(19));
    }

    void aFailedEncodeLeavesNoCaptureBehind()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const CapturePublisher::Reservation reservation = CapturePublisher::reserve(
            dir.path(), QStringLiteral("yyyy-MM-dd_HH-mm-ss"), QStringLiteral(".png"));
        QVERIFY(reservation.isValid());
        CapturePublisher::discard(reservation);
        QVERIFY(!QFileInfo::exists(reservation.pendingPath));
        QVERIFY(!QFileInfo::exists(reservation.finalPath));
        // The name is free again, so the next capture reuses it rather than
        // leaving a gap in the numbering.
        const CapturePublisher::Reservation again = CapturePublisher::reserve(
            dir.path(), QStringLiteral("yyyy-MM-dd_HH-mm-ss"), QStringLiteral(".png"));
        QCOMPARE(again.finalPath, reservation.finalPath);
    }

    void neverReservesANameACaptureAlreadyOccupies()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const CapturePublisher::Reservation first = CapturePublisher::reserve(
            dir.path(), QStringLiteral("yyyy-MM-dd_HH-mm-ss"), QStringLiteral(".png"));
        QVERIFY(first.isValid());
        QVERIFY(CapturePublisher::publish(first));

        const CapturePublisher::Reservation second = CapturePublisher::reserve(
            dir.path(), QStringLiteral("yyyy-MM-dd_HH-mm-ss"), QStringLiteral(".png"));
        QVERIFY(second.isValid());
        QVERIFY(second.finalPath != first.finalPath);
        QVERIFY(QFileInfo::exists(first.finalPath));
    }

    // The replay path used to name a clip with a bare timestamp, delete
    // whatever held that name and rename its .partial on top. Two saves inside
    // one second therefore left one clip where there should have been two.
    void twoClipSavesInsideOneSecondBothSurvive()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const auto exportClip = [&dir](const char* bytes) {
            const CapturePublisher::Reservation reservation = CapturePublisher::reserve(
                dir.path(), QStringLiteral("yyyy-MM-dd_HH-mm-ss"), QStringLiteral(".mp4"));
            {
                QFile pending(reservation.pendingPath);
                pending.open(QIODevice::WriteOnly);
                pending.write(bytes);
            }
            return reservation;
        };

        const CapturePublisher::Reservation first = exportClip("first-clip");
        const CapturePublisher::Reservation second = exportClip("second-clip");
        QVERIFY(first.isValid());
        QVERIFY(second.isValid());
        QVERIFY(first.finalPath != second.finalPath);
        QVERIFY(CapturePublisher::publish(first));
        QVERIFY(CapturePublisher::publish(second));

        QCOMPARE(QDir(dir.path()).entryList({ QStringLiteral("*.mp4") }, QDir::Files).size(),
                 qsizetype(2));
        QFile older(first.finalPath);
        QVERIFY(older.open(QIODevice::ReadOnly));
        QCOMPARE(older.readAll(), QByteArray("first-clip"));   // untouched by the later save
    }

    // Every failure path gives the reservation back and nothing else. The old
    // code removed the final path too, so a failed export could delete a clip
    // saved earlier that happened to carry the same timestamp.
    void aFailedExportNeverDeletesAnExistingClip()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const CapturePublisher::Reservation saved = CapturePublisher::reserve(
            dir.path(), QStringLiteral("yyyy-MM-dd_HH-mm-ss"), QStringLiteral(".mp4"));
        {
            QFile pending(saved.pendingPath);
            QVERIFY(pending.open(QIODevice::WriteOnly));
            pending.write("a clip the user already has");
        }
        QVERIFY(CapturePublisher::publish(saved));

        const CapturePublisher::Reservation failing = CapturePublisher::reserve(
            dir.path(), QStringLiteral("yyyy-MM-dd_HH-mm-ss"), QStringLiteral(".mp4"));
        QVERIFY(failing.isValid());
        CapturePublisher::discard(failing);

        QVERIFY(!QFileInfo::exists(failing.finalPath));
        QVERIFY(!QFileInfo::exists(failing.pendingPath));
        QFile survivor(saved.finalPath);
        QVERIFY(survivor.open(QIODevice::ReadOnly));
        QCOMPARE(survivor.readAll(), QByteArray("a clip the user already has"));
    }

    // A clip and its preview must stay a pair: the preview inherits the _2 the
    // reservation had to add, so the second save cannot overwrite the first
    // clip's thumbnail either.
    void aThumbnailFollowsTheNameItsClipWasGiven()
    {
        QTemporaryDir clips;
        QTemporaryDir thumbs;
        QVERIFY(clips.isValid() && thumbs.isValid());

        const CapturePublisher::Reservation first = CapturePublisher::reserve(
            clips.path(), QStringLiteral("yyyy-MM-dd_HH-mm-ss"), QStringLiteral(".mp4"));
        const CapturePublisher::Reservation second = CapturePublisher::reserve(
            clips.path(), QStringLiteral("yyyy-MM-dd_HH-mm-ss"), QStringLiteral(".mp4"));
        const QString firstThumb = CapturePublisher::companionPath(
            first.finalPath, thumbs.path(), QStringLiteral("_clip.png"));
        const QString secondThumb = CapturePublisher::companionPath(
            second.finalPath, thumbs.path(), QStringLiteral("_clip.png"));

        QVERIFY(firstThumb != secondThumb);
        // ThumbnailService reattaches a preview by "<clip base>_clip.png", so
        // the companion has to keep exactly that shape.
        QCOMPARE(QFileInfo(secondThumb).fileName(),
                 QFileInfo(second.finalPath).completeBaseName() + QStringLiteral("_clip.png"));
        QVERIFY(secondThumb.endsWith(QStringLiteral("_2_clip.png")));
    }

    static void writeAged(const QString& path, const QByteArray& data)
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(data);
        // setFileTime needs the handle, so age it before closing.
        QVERIFY(file.setFileTime(QDateTime::currentDateTime().addSecs(-3600),
                                 QFileDevice::FileModificationTime));
    }

    // A capture root can be Videos or Downloads, where a browser leaves its own
    // .part files. Only a .part the journal shows GameHQ reserved may go.
    void recoverFinalizedClipsOnly()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto journal = dir.filePath(QStringLiteral("pending.journal"));
        CapturePublisher::setOwnershipJournal(journal);
        const auto pending = dir.filePath(QStringLiteral("test.mp4.part"));
        const auto other = dir.filePath(QStringLiteral("replacement.mp4.part"));
        QFile log(journal);
        QVERIFY(log.open(QIODevice::WriteOnly | QIODevice::Text));
        for (const auto& file : {pending, other}) {
            writeAged(file, "finalized");
            log.write(file.toUtf8() + '|' + MediaIdentity::snapshot(file).toUtf8() + '\n');
        }
        log.close();
        writeAged(other, "unrelated replacement");
        QCOMPARE(CapturePublisher::sweepStale(dir.path(), 600), 0);
        QCOMPARE(CapturePublisher::recoverFinalized(dir.path(), false), 1);
        QCOMPARE(CapturePublisher::recoverFinalized(dir.path(), true), 1);
        QVERIFY(QFileInfo::exists(pending.chopped(5)));
        QVERIFY(QFileInfo::exists(other));
        QCOMPARE(CapturePublisher::recoverFinalized(dir.path(), true), 0);
        CapturePublisher::setOwnershipJournal({});
    }

    void failedIndexCanRetryAfterRename()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile log(dir.filePath("pending.journal"));
        CapturePublisher::setOwnershipJournal(log.fileName());
        const auto reset = qScopeGuard([] { CapturePublisher::setOwnershipJournal({}); });
        const QString path = dir.filePath("test.mp4.part");
        writeAged(path, "finished");
        QVERIFY(log.open(QIODevice::WriteOnly));
        log.write(path.toUtf8() + '|' + MediaIdentity::snapshot(path).toUtf8() + '\n');
        log.close();
        int calls = 0;
        const auto commit = [&](const QString& file) {
            return file == path.chopped(5) && ++calls == 2;
        };
        QCOMPARE(CapturePublisher::recoverFinalized(dir.path(), true, commit), 0);
        QVERIFY(QFileInfo::exists(path.chopped(5)));
        QCOMPARE(CapturePublisher::recoverFinalized(dir.path(), false), 1);
        QCOMPARE(CapturePublisher::recoverFinalized(dir.path(), true, commit), 1);
        QCOMPARE(CapturePublisher::recoverFinalized(dir.path(), true, commit), 0);
        QCOMPARE(calls, 2);
    }

    void offlineClipSurvivesScreenshotCleanup()
    {
        QTemporaryDir base;
        QVERIFY(base.isValid());
        QDir root(base.path());
        QVERIFY(root.mkdir("screenshots"));
        QVERIFY(root.mkdir("clips"));
        CapturePublisher::setOwnershipJournal(root.filePath("pending.journal"));
        const auto reset = qScopeGuard([] { CapturePublisher::setOwnershipJournal({}); });
        const auto clip = CapturePublisher::reserve(root.filePath("clips"), "'ready'", ".mp4");
        QVERIFY(clip.isValid());
        writeAged(clip.pendingPath, "complete");
        CapturePublisher::markFinalized(clip);
        QFile blocker(clip.finalPath);
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.close();
        QVERIFY(!CapturePublisher::publish(clip));
        QVERIFY(blocker.remove());
        QVERIFY(root.rename("clips", "offline"));
        QCOMPARE(CapturePublisher::sweepStale(root.filePath("screenshots"), 0), 0);
        QCOMPARE(CapturePublisher::sweepStale(root.path(), 0), 0);
        QVERIFY(root.rename("offline", "clips"));
        QCOMPARE(CapturePublisher::recoverFinalized(root.filePath("clips"), true), 1);
        QCOMPARE(CapturePublisher::recoverFinalized(root.filePath("clips"), true), 0);
    }

    void sweepRemovesOnlyAbandonedFilesGameHQOwns()
    {
        QTemporaryDir dir;
        QTemporaryDir data;
        QVERIFY(dir.isValid() && data.isValid());
        const QString journal = data.path() + QStringLiteral("/pending-captures.journal");
        CapturePublisher::setOwnershipJournal(journal);
        QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("Some Game/Screenshots")));
        const QString nested = dir.path() + QStringLiteral("/Some Game/Screenshots");

        const CapturePublisher::Reservation running = CapturePublisher::reserve(
            nested, QStringLiteral("yyyy-MM-dd_HH-mm-ss"), QStringLiteral(".png"));
        QVERIFY(running.isValid());
        // Even an old file this process is still writing is never swept.
        writeAged(running.pendingPath, "encoding");

        // A leftover from a crashed GameHQ: recorded in the journal by the
        // previous run, and old.
        const QString abandoned = nested + QStringLiteral("/2020-01-01_00-00-00.png")
            + CapturePublisher::kPendingSuffix;
        writeAged(abandoned, "stale");
        {
            QFile file(journal);
            QVERIFY(file.open(QIODevice::Append | QIODevice::Text));
            file.write(abandoned.toUtf8() + "|pending:"
                       + MediaIdentity::snapshot(abandoned, false).toUtf8() + '\n');
        }
        writeAged(abandoned, "stale after partial write");

        // Another program's download: same suffix, same age, never ours.
        const QString foreign = nested + QStringLiteral("/movie.mkv")
            + CapturePublisher::kPendingSuffix;
        writeAged(foreign, "someone else's");

        // A real capture next to them must not be touched.
        const QString keeper = nested + QStringLiteral("/keep-me.png");
        writeAged(keeper, "image");

        QCOMPARE(CapturePublisher::sweepStale(dir.path(), 600), 1);
        QVERIFY(!QFileInfo::exists(abandoned));
        QVERIFY(QFileInfo::exists(running.pendingPath));
        QVERIFY(QFileInfo::exists(foreign));
        QVERIFY(QFileInfo::exists(keeper));

        // Publishing drops the entry, so nothing of it is left to sweep.
        QVERIFY(CapturePublisher::publish(running));
        QFile file(journal);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.readAll().trimmed().isEmpty());
        CapturePublisher::setOwnershipJournal({});
    }

    void sweepRejectsReplacementAndLegacyReservations()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile journal(dir.filePath("pending.journal"));
        CapturePublisher::setOwnershipJournal(journal.fileName());
        const auto reset = qScopeGuard([] { CapturePublisher::setOwnershipJournal({}); });
        const QString path = dir.filePath("same-name.png.part");
        const QString legacy = dir.filePath("legacy.png.part");
        const QString unverified = dir.filePath("no-id.png.part");
        const QString video = dir.filePath("complete.mp4.part");
        writeAged(path, "old file");
        writeAged(video, "possibly complete remux");
        writeAged(legacy, "legacy file");
        writeAged(unverified, "unverified file");
        QVERIFY(journal.open(QIODevice::WriteOnly));
        for (const auto& file : {path, video}) {
            const auto stable = MediaIdentity::snapshot(file, false);
            QVERIFY(!stable.isEmpty());
            journal.write(file.toUtf8() + "|pending:" + stable.toUtf8() + '\n');
        }
        journal.write(legacy.toUtf8() + '\n');
        journal.write(unverified.toUtf8() + "|pending:\n");
        journal.close();
        QVERIFY(QFile::rename(path, dir.filePath("original")));
        writeAged(path, "different file");
        QCOMPARE(CapturePublisher::sweepStale(dir.path(), 600), 0);
        for (const auto& file : {path, video, legacy, unverified})
            QVERIFY(QFileInfo::exists(file));
        QCOMPARE(CapturePublisher::recoverFinalized(dir.path(), true), 0);
    }

    void sweepWithoutAJournalDeletesNothing()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CapturePublisher::setOwnershipJournal({});
        const QString stale = dir.path() + QStringLiteral("/2020-01-01_00-00-00.png")
            + CapturePublisher::kPendingSuffix;
        writeAged(stale, "stale");
        QCOMPARE(CapturePublisher::sweepStale(dir.path(), 600), 0);
        QVERIFY(QFileInfo::exists(stale));
    }
};

QTEST_GUILESS_MAIN(TestCapturePublisher)
#include "tst_capturepublisher.moc"
