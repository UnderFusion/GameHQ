#include "storage/CaptureDatabase.h"
#include "ui/CaptureLibraryService.h"
#include "ui/GalleryModel.h"
#include "core/MediaIdentity.h"
#include <QSignalSpy>
#include <QElapsedTimer>
#include <QTimer>

#include <QFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>
#include <QVariant>

#include <memory>

// Deleting a capture writes to two stores that can fail independently: the
// media file on disk and the library row. The old code removed the row even
// when the file could not be deleted, so a locked file made the capture vanish
// from the library while still filling the drive, and bulk deletion always
// reported success. These tests pin the recoverable behaviour instead.
//
// Filesystem failures are injected through CaptureFileOps rather than by
// locking real files, so the outcome does not depend on Windows lock timing.
// The Recycle Bin move is simulated by a plain remove: these tests pin the
// policy, and must not fill the real Recycle Bin of the machine running them.
// The database failure is a real one: a SQLite trigger that aborts the
// tombstone UPDATE.
class TestCaptureLibraryDeletion : public QObject
{
    Q_OBJECT

private:
    struct RawConnection
    {
        QString name;
        QSqlDatabase db;

        explicit RawConnection(const QString& path)
            : name(QUuid::createUuid().toString())
        {
            db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
            db.setDatabaseName(path);
            db.open();
        }
        ~RawConnection()
        {
            db = QSqlDatabase();
            QSqlDatabase::removeDatabase(name);
        }
    };

    // One library with real files on disk, its database, and the model the
    // service deletes through.
    struct Library
    {
        QTemporaryDir dir;
        std::unique_ptr<CaptureDatabase> db;
        std::unique_ptr<GalleryModel> model;

        QString dbPath() const { return dir.filePath(QStringLiteral("gamehq.db")); }

        bool open()
        {
            db = std::make_unique<CaptureDatabase>(dbPath());
            if (!db->open())
                return false;
            model = std::make_unique<GalleryModel>(db.get());
            return true;
        }

        QString writeFile(const QString& name) const
        {
            const QString path = dir.filePath(name);
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly))
                return {};
            f.write("x");
            return path;
        }

        // Returns the capture id, or -1.
        int addCapture(const QString& mediaName, const QString& thumbName, QString* mediaPath,
                       QString* thumbPath, const QString& source = QStringLiteral("GameHQ"))
        {
            const QString media = writeFile(mediaName);
            if (media.isEmpty())
                return -1;
            const int id = db->insertCapture(media, QStringLiteral("screenshot"),
                                             QStringLiteral("Test Game"),
                                             QStringLiteral("2026-09-06T10:00:00"),
                                             source);
            if (id <= 0)
                return -1;
            QString thumb;
            if (!thumbName.isEmpty()) {
                thumb = writeFile(thumbName);
                db->setThumbnail(id, thumb);
            }
            model->refresh();
            if (mediaPath)
                *mediaPath = media;
            if (thumbPath)
                *thumbPath = thumb;
            return id;
        }

        int rowOf(int captureId) const
        {
            for (int row = 0; row < model->rowCount(); ++row) {
                const CaptureRecord* r = model->record(row);
                if (r && r->id == captureId)
                    return row;
            }
            return -1;
        }
    };

    // deleted_at of one row: null while the capture is still in the library,
    // set once it has been tombstoned.
    static bool stillInLibrary(QSqlDatabase& db, int captureId)
    {
        QSqlQuery q(db);
        q.prepare(QStringLiteral("SELECT deleted_at FROM captures WHERE id = :id"));
        q.bindValue(QStringLiteral(":id"), captureId);
        if (!q.exec() || !q.next())
            return false;
        return q.value(0).isNull();
    }

    // File ops that behave like the real filesystem except for the paths whose
    // removal or Recycle Bin move is told to fail. Every trashed path is recorded.
    static CaptureFileOps failingRemovals(const QStringList& failing,
                                          QStringList* trashed = nullptr)
    {
        const auto removeUnlessFailing = [failing](const QString& path) {
            if (failing.contains(path))
                return false;
            return QFile::remove(path);
        };
        return CaptureFileOps{
            [](const QString& path) { return QFile::exists(path); },
            removeUnlessFailing,
            [removeUnlessFailing, trashed](const QString& path) {
                if (trashed)
                    trashed->append(path);
                return removeUnlessFailing(path);
            },
        };
    }

    static CaptureFileOps localOps(QStringList* trashed = nullptr)
    {
        return failingRemovals({}, trashed);
    }

private slots:
    void largePreviewYieldsAndDropsCancelledResults()
    {
        Library lib;
        QVERIFY(lib.open());
        QVariantList rows;
        QString file;
        for (int i = 0; i < 80; ++i) {
            QVERIFY(lib.addCapture(QString::number(i) + ".png", {}, &file, nullptr) > 0);
            rows.append(i);
        }
        auto* model = lib.model.get();
        const auto slow = [](const QString& path) {
            QThread::msleep(2);
            return MediaIdentity::snapshot(path);
        };
        QElapsedTimer elapsed;
        elapsed.start();
        for (int i = 0; i < rows.size(); ++i)
            QVERIFY(!slow(model->record(i)->filePath).isEmpty());
        const auto serial = elapsed.restart();
        QSignalSpy ready(model, &GalleryModel::deletionPreviewReady);
        model->startDeletionPreview(rows, slow);
        const auto dispatch = elapsed.restart();
        model->cancelDeletionPreview();
        bool ticked = false;
        QTimer::singleShot(0, model, [&] { ticked = true; });
        model->startDeletionPreview(rows, [slow, file](const QString& path) {
            return path == file ? QString() : slow(path);
        });
        QTRY_COMPARE(ready.count(), 1);
        QVERIFY(ticked);
        qInfo() << "80 simulated slow files, synchronous / dispatch / ready (ms)"
                << serial << dispatch << elapsed.elapsed();
        const auto targets = ready.first().first().toList();
        QCOMPARE(targets.size(), 80);
        QCOMPARE(model->confirmedRows(targets).size(), 79);
        QStringList trashed;
        CaptureLibraryService service(lib.db.get(), model, nullptr, localOps(&trashed));
        CaptureDeletionResult outcome;
        service.deleteConfirmed(targets, [&](CaptureDeletionResult r) { outcome = r; });
        QTRY_COMPARE(outcome.requested, 80);
        QCOMPARE(outcome.failed, 1);
        QCOMPARE(outcome.removed, 79);
        QVERIFY(QFile::exists(file));
        QCOMPARE(ready.count(), 1);
    }

    void confirmedBatchesYieldAndProtectReplacements()
    {
        Library lib;
        QVERIFY(lib.open());
        QStringList trashed;
        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr, localOps(&trashed));
        QVariantList rows;
        QString file;
        for (int i = 0; i < 20; ++i) {
            QVERIFY(lib.addCapture(QString::number(i) + ".png", {}, &file, nullptr) > 0);
            rows.append(i);
        }
        const auto targets = lib.model->deletionTargets(rows);
        QCOMPARE(targets.size(), 20);
        CaptureDeletionResult outcome;
        service.deleteConfirmed(targets, [&](CaptureDeletionResult r) { outcome = r; });
        QVERIFY(trashed.isEmpty());
        QVERIFY(QFile::rename(file, file + ".old"));
        QVERIFY(!lib.writeFile(QFileInfo(file).fileName()).isEmpty());
        QTRY_COMPARE(outcome.requested, 20);
        QCOMPARE(outcome.removed, 19);
        QCOMPARE(outcome.failed, 1);
        QVERIFY(QFile::exists(file));
        QCOMPARE(lib.model->rowCount(), 1);
    }

    // The confirmed list is what gets deleted, not whatever the gallery shows
    // by the time each slice runs. Identity and origin still decide per file.
    void confirmedBatchSurvivesAFilterChange()
    {
        Library lib;
        QVERIFY(lib.open());
        QStringList trashed;
        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr, localOps(&trashed));
        QVariantList rows;
        QString file;
        QString imported;
        for (int i = 0; i < 40; ++i) {
            QVERIFY(lib.addCapture(QString::number(i) + ".png", {}, &file, nullptr) > 0);
            rows.append(i);
        }
        QVERIFY(lib.addCapture(QStringLiteral("theirs.png"), {}, &imported, nullptr,
                               QStringLiteral("Imported")) > 0);
        rows.append(40);
        const auto targets = lib.model->deletionTargets(rows);
        QCOMPARE(targets.size(), 41);

        CaptureDeletionResult outcome;
        service.deleteConfirmed(targets, [&](CaptureDeletionResult r) { outcome = r; });
        lib.model->setFilter(QStringLiteral("clips"));
        QCOMPARE(lib.model->rowCount(), 0);
        QVERIFY(QFile::rename(file, file + ".old"));
        QVERIFY(!lib.writeFile(QFileInfo(file).fileName()).isEmpty());
        QTRY_COMPARE(outcome.requested, 41);
        QCOMPARE(outcome.removed, 39);
        QCOMPARE(outcome.failed, 1);         // replaced after the confirmation
        QCOMPARE(outcome.keptImported, 1);
        QCOMPARE(trashed.size(), 39);
        QVERIFY(QFile::exists(file));
        QVERIFY(QFile::exists(imported));
        lib.model->setFilter(QStringLiteral("all"));
        QCOMPARE(lib.model->rowCount(), 2);
    }

    // Nothing exotic: file and row both go away, and the caller learns the
    // library changed.
    void removesFileAndRow()
    {
        Library lib;
        QVERIFY(lib.open());
        QString media;
        QString thumb;
        const int id = lib.addCapture(QStringLiteral("shot.png"), QStringLiteral("shot.thumb.jpg"),
                                      &media, &thumb);
        QVERIFY(id > 0);

        QStringList trashed;
        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr,
                                      localOps(&trashed));
        const CaptureDeletionResult r = service.deleteCapture(lib.model.get(), lib.rowOf(id));

        QCOMPARE(trashed, QStringList{ media });   // media to the Recycle Bin, unrelated file retained
        QCOMPARE(r.requested, 1);
        QCOMPARE(r.removed, 1);
        QCOMPARE(r.failed, 0);
        QCOMPARE(r.inconsistent, 0);
        QVERIFY(r.libraryChanged());
        QVERIFY(!QFile::exists(media));
        QVERIFY(QFile::exists(thumb)); // unrelated path outside the owned cache
        RawConnection raw(lib.dbPath());
        QVERIFY(!stillInLibrary(raw.db, id));
    }

    // A capture whose file someone already deleted by hand must still be
    // removable from the library.
    void absentFileIsIdempotentSuccess()
    {
        Library lib;
        QVERIFY(lib.open());
        QString media;
        QString unused;
        const int id = lib.addCapture(QStringLiteral("gone.png"), QString(), &media, &unused);
        QVERIFY(id > 0);
        QVERIFY(QFile::remove(media));

        // Any remove() or trash() call here would be for a file that is not there any more.
        CaptureFileOps ops{
            [](const QString& path) { return QFile::exists(path); },
            [](const QString&) { return false; },
            [](const QString&) { return false; },
        };
        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr, ops);
        const CaptureDeletionResult r = service.deleteCapture(lib.model.get(), lib.rowOf(id));

        QCOMPARE(r.removed, 1);
        QCOMPARE(r.failed, 0);
        QVERIFY(r.libraryChanged());
        RawConnection raw(lib.dbPath());
        QVERIFY(!stillInLibrary(raw.db, id));
    }

    // The regression this item is about: a file that cannot be deleted keeps
    // its library entry and its thumbnail, and does not claim success.
    void fileFailureKeepsRowAndThumbnail()
    {
        Library lib;
        QVERIFY(lib.open());
        QString media;
        QString thumb;
        const int id = lib.addCapture(QStringLiteral("locked.png"),
                                      QStringLiteral("locked.thumb.jpg"), &media, &thumb);
        QVERIFY(id > 0);

        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr,
                                      failingRemovals({ media }));
        const CaptureDeletionResult r = service.deleteCapture(lib.model.get(), lib.rowOf(id));

        QCOMPARE(r.requested, 1);
        QCOMPARE(r.removed, 0);
        QCOMPARE(r.failed, 1);
        QCOMPARE(r.inconsistent, 0);
        QVERIFY(!r.libraryChanged());
        QVERIFY(QFile::exists(media));
        QVERIFY(QFile::exists(thumb));
        RawConnection raw(lib.dbPath());
        QVERIFY(stillInLibrary(raw.db, id));
    }

    // File gone, row still there: the truth is "inconsistent", not "deleted",
    // and the row plus thumbnail survive so a rescan can reconcile it.
    void dbFailureAfterFileRemovalIsInconsistent()
    {
        Library lib;
        QVERIFY(lib.open());
        QString media;
        QString thumb;
        const int id = lib.addCapture(QStringLiteral("orphan.png"),
                                      QStringLiteral("orphan.thumb.jpg"), &media, &thumb);
        QVERIFY(id > 0);

        RawConnection raw(lib.dbPath());
        QSqlQuery trigger(raw.db);
        QVERIFY2(trigger.exec(QStringLiteral(
                     "CREATE TRIGGER block_delete BEFORE UPDATE OF deleted_at ON captures "
                     "BEGIN SELECT RAISE(ABORT, 'blocked'); END")),
                 qPrintable(trigger.lastError().text()));

        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr,
                                      localOps());
        const CaptureDeletionResult r = service.deleteCapture(lib.model.get(), lib.rowOf(id));

        QCOMPARE(r.removed, 0);
        QCOMPARE(r.failed, 0);
        QCOMPARE(r.inconsistent, 1);
        QVERIFY(!r.libraryChanged());
        QVERIFY(!QFile::exists(media));
        QVERIFY2(QFile::exists(thumb), "the thumbnail is the only preview left for reconciliation");
        QVERIFY(stillInLibrary(raw.db, id));
    }

    // A thumbnail is regenerated on demand, so failing to delete it must not
    // fail the deletion.
    void thumbnailFailureStillSucceeds()
    {
        Library lib;
        QVERIFY(lib.open());
        QString media;
        QString thumb;
        const int id = lib.addCapture(QStringLiteral("keepthumb.png"),
                                      QStringLiteral("keepthumb.thumb.jpg"), &media, &thumb);
        QVERIFY(id > 0);

        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr,
                                      failingRemovals({ thumb }));
        const CaptureDeletionResult r = service.deleteCapture(lib.model.get(), lib.rowOf(id));

        QCOMPARE(r.removed, 1);
        QCOMPARE(r.failed, 0);
        QCOMPARE(r.inconsistent, 0);
        QVERIFY(r.libraryChanged());
        QVERIFY(!QFile::exists(media));
        QVERIFY(QFile::exists(thumb));
        RawConnection raw(lib.dbPath());
        QVERIFY(!stillInLibrary(raw.db, id));
    }

    // Bulk deletion reports what happened per item instead of a blanket true.
    void bulkBatchReportsExactCounts()
    {
        Library lib;
        QVERIFY(lib.open());
        QString okMedia;
        QString okThumb;
        QString absentMedia;
        QString lockedMedia;
        QString lockedThumb;
        QString unused;
        const int okId = lib.addCapture(QStringLiteral("bulk-ok.png"),
                                        QStringLiteral("bulk-ok.thumb.jpg"), &okMedia, &okThumb);
        const int absentId = lib.addCapture(QStringLiteral("bulk-absent.png"), QString(),
                                            &absentMedia, &unused);
        const int lockedId = lib.addCapture(QStringLiteral("bulk-locked.png"),
                                            QStringLiteral("bulk-locked.thumb.jpg"), &lockedMedia,
                                            &lockedThumb);
        QVERIFY(okId > 0 && absentId > 0 && lockedId > 0);
        QVERIFY(QFile::remove(absentMedia));

        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr,
                                      failingRemovals({ lockedMedia }));
        const QVariantList rows{ lib.rowOf(okId), lib.rowOf(absentId), lib.rowOf(lockedId) };
        const CaptureDeletionResult r = service.deleteCaptures(lib.model.get(), rows);

        QCOMPARE(r.requested, 3);
        QCOMPARE(r.removed, 2);
        QCOMPARE(r.failed, 1);
        QCOMPARE(r.inconsistent, 0);
        QVERIFY(r.libraryChanged());
        QVERIFY(!r.allRemoved());

        RawConnection raw(lib.dbPath());
        QVERIFY(!stillInLibrary(raw.db, okId));
        QVERIFY(!stillInLibrary(raw.db, absentId));
        QVERIFY2(stillInLibrary(raw.db, lockedId), "a failed file deletion keeps its library entry");
        QVERIFY(QFile::exists(lockedMedia));
        QVERIFY(QFile::exists(lockedThumb));
    }

    // A batch in which nothing could be deleted must not look like a change.
    void bulkAllFailuresChangeNothing()
    {
        Library lib;
        QVERIFY(lib.open());
        QString firstMedia;
        QString secondMedia;
        QString unused;
        const int firstId = lib.addCapture(QStringLiteral("all-fail-1.png"), QString(),
                                           &firstMedia, &unused);
        const int secondId = lib.addCapture(QStringLiteral("all-fail-2.png"), QString(),
                                            &secondMedia, &unused);
        QVERIFY(firstId > 0 && secondId > 0);

        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr,
                                      failingRemovals({ firstMedia, secondMedia }));
        const QVariantList rows{ lib.rowOf(firstId), lib.rowOf(secondId) };
        const CaptureDeletionResult r = service.deleteCaptures(lib.model.get(), rows);

        QCOMPARE(r.requested, 2);
        QCOMPARE(r.removed, 0);
        QCOMPARE(r.failed, 2);
        QVERIFY(!r.libraryChanged());
        RawConnection raw(lib.dbPath());
        QVERIFY(stillInLibrary(raw.db, firstId));
        QVERIFY(stillInLibrary(raw.db, secondId));
    }

    // Owner policy: a file found in an imported or watched folder is the user's
    // original. Delete leaves the file, its thumbnail and its library row alone
    // and says so, instead of removing or trashing anything.
    void importedOriginalIsNeverTouched()
    {
        Library lib;
        QVERIFY(lib.open());
        QString media;
        QString thumb;
        const int id = lib.addCapture(QStringLiteral("steam.png"), QStringLiteral("steam.thumb.jpg"),
                                      &media, &thumb, QStringLiteral("Imported"));
        QVERIFY(id > 0);

        QStringList trashed;
        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr, localOps(&trashed));
        const CaptureDeletionResult r = service.deleteCapture(lib.model.get(), lib.rowOf(id));

        QCOMPARE(r.requested, 1);
        QCOMPARE(r.keptImported, 1);
        QCOMPARE(r.removed, 0);
        QCOMPARE(r.failed, 0);
        QVERIFY(!r.libraryChanged());
        QVERIFY(trashed.isEmpty());
        QVERIFY(QFile::exists(media));
        QVERIFY(QFile::exists(thumb));
        RawConnection raw(lib.dbPath());
        QVERIFY(stillInLibrary(raw.db, id));
    }

    // A Recycle Bin move that fails is a failure. There is no fallback to a
    // permanent delete, even though a plain remove would have worked.
    void failedTrashNeverFallsBackToPermanentDelete()
    {
        Library lib;
        QVERIFY(lib.open());
        QString media;
        QString unused;
        const int id = lib.addCapture(QStringLiteral("nobin.png"), QString(), &media, &unused);
        QVERIFY(id > 0);

        CaptureFileOps ops{
            [](const QString& path) { return QFile::exists(path); },
            [](const QString& path) { return QFile::remove(path); },
            [](const QString&) { return false; },
        };
        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr, ops);
        const CaptureDeletionResult r = service.deleteCapture(lib.model.get(), lib.rowOf(id));

        QCOMPARE(r.failed, 1);
        QCOMPARE(r.removed, 0);
        QVERIFY(QFile::exists(media));
        RawConnection raw(lib.dbPath());
        QVERIFY(stillInLibrary(raw.db, id));
    }

    // A mixed bulk selection trashes only GameHQ's own capture.
    void bulkKeepsImportedAndTrashesOwn()
    {
        Library lib;
        QVERIFY(lib.open());
        QString ownMedia;
        QString importedMedia;
        QString unused;
        const int ownId = lib.addCapture(QStringLiteral("own.png"), QString(), &ownMedia, &unused);
        const int importedId = lib.addCapture(QStringLiteral("nvidia.png"), QString(),
                                              &importedMedia, &unused, QStringLiteral("Imported"));
        QVERIFY(ownId > 0 && importedId > 0);

        QStringList trashed;
        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr, localOps(&trashed));
        const QVariantList rows{ lib.rowOf(ownId), lib.rowOf(importedId) };
        const CaptureDeletionResult r = service.deleteCaptures(lib.model.get(), rows);

        QCOMPARE(r.requested, 2);
        QCOMPARE(r.removed, 1);
        QCOMPARE(r.keptImported, 1);
        QCOMPARE(r.failed, 0);
        QCOMPARE(trashed, QStringList{ ownMedia });
        QVERIFY(QFile::exists(importedMedia));
        RawConnection raw(lib.dbPath());
        QVERIFY(!stillInLibrary(raw.db, ownId));
        QVERIFY(stillInLibrary(raw.db, importedId));
    }
};

QTEST_MAIN(TestCaptureLibraryDeletion)
#include "tst_capturelibrarydeletion.moc"
