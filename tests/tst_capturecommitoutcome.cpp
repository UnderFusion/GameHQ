#include "storage/CaptureDatabase.h"
#include "ui/CaptureLibraryService.h"
#include "ui/GalleryModel.h"
#include "ui/CaptureFeedback.h"

#include <QDateTime>
#include <QFile>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include <memory>

// Saving a capture writes to two stores that fail independently: the media file
// the encoder produced, and the library row that makes it visible. The commit
// used to swallow a rejected insert, so the toast said "Screenshot saved" for a
// file no gallery would ever show. These tests pin the three answers the commit
// can honestly give, because App.cpp turns them straight into what the user
// reads.
//
// The insert failure is a real one — a SQLite trigger that aborts INSERT — not a
// mocked return value, so the outcome survives changes inside insertCapture.
class TestCaptureCommitOutcome : public QObject
{
    Q_OBJECT

private:
    struct Library
    {
        QTemporaryDir dir;
        std::unique_ptr<CaptureDatabase> db;
        std::unique_ptr<GalleryModel> model;
        QString rawName;

        ~Library()
        {
            if (!rawName.isEmpty())
                QSqlDatabase::removeDatabase(rawName);
        }

        bool open()
        {
            db = std::make_unique<CaptureDatabase>(dir.filePath(QStringLiteral("gamehq.db")));
            if (!db->open())
                return false;
            model = std::make_unique<GalleryModel>(db.get());
            return true;
        }

        QString writeFile(const QString& name)
        {
            const QString path = dir.filePath(name);
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly))
                return {};
            f.write("x");
            return path;
        }

        // Every later insert into captures is refused, exactly as a corrupt or
        // read-only library would refuse it.
        bool refuseInserts()
        {
            rawName = QUuid::createUuid().toString();
            QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), rawName);
            raw.setDatabaseName(dir.filePath(QStringLiteral("gamehq.db")));
            if (!raw.open())
                return false;
            QSqlQuery q(raw);
            const bool ok = q.exec(QStringLiteral(
                "CREATE TRIGGER refuse_inserts BEFORE INSERT ON captures "
                "BEGIN SELECT RAISE(ABORT, 'library is read-only'); END"));
            raw.close();
            return ok;
        }
    };

private slots:
    void feedbackPreferencesAndDuplicateDelivery()
    {
        CaptureFeedback::Outcomes seen;
        QVERIFY(seen.complete(3));
        QVERIFY(seen.complete(1));
        QVERIFY(!seen.complete(3));
        QVERIFY(seen.complete(0));
        QVERIFY(seen.complete(0));
        using Outcome = CaptureCommitOutcome;
        QVERIFY(!CaptureFeedback::decide(Outcome::Indexed, true, false, false).notify);
        QVERIFY(CaptureFeedback::decide(Outcome::Indexed, true, true, false).sound.isEmpty());
        QVERIFY(CaptureFeedback::decide(Outcome::MediaOnly, true, false, true).notify);
        QVERIFY(!CaptureFeedback::decide(Outcome::Failed, false, true, true).notify);
        QCOMPARE(CaptureFeedback::decide(Outcome::Failed, true, false, true).sound, "error");
    }

    // The ordinary path: file on disk, row in the library, nothing to explain.
    void deletedPathGetsFreshIdentityAcrossRestart()
    {
        Library lib;
        QVERIFY(lib.open());
        const QString path = lib.writeFile(QStringLiteral("again.mp4"));
        int previous = 0;
        {
            CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr,
                                          CaptureFileOps::systemOps());
            QCOMPARE(service.commitClip(path, "Game", {}), CaptureCommitOutcome::Indexed);
            previous = lib.model->record(0)->id;
            QVERIFY(lib.db->setFavorite(previous, true));
            QVERIFY(lib.db->deleteCapture(previous));
            lib.model->refresh();
            QCOMPARE(lib.db->setCapturesMissing({CaptureDatabase::storedPathKey(path)}, true), 1);
            QVERIFY(!lib.db->isListed(path));
            QCOMPARE(service.commitClip(path, "Game", {}), CaptureCommitOutcome::Indexed);
            QCOMPARE(lib.model->rowCount(), 1);
            QVERIFY(lib.model->record(0)->id != previous);
            QVERIFY(!lib.model->record(0)->isFavorite);
        }
        lib.model.reset();
        lib.db.reset();
        QVERIFY(lib.open());
        QCOMPARE(lib.model->rowCount(), 1);
        QVERIFY(!lib.db->setFavorite(previous, true));
        GalleryModel other(lib.db.get());
        other.setFilter("favorites");
        lib.model->toggleFavorite(0);
        QCOMPARE(other.rowCount(), 1);
        other.toggleFavorite(0);
        QCOMPARE(other.rowCount(), 0);
        QVERIFY(!lib.model->record(0)->isFavorite);
    }

    void clipCommitReportsIndexed()
    {
        Library lib;
        QVERIFY(lib.open());
        const QString clip = lib.writeFile(QStringLiteral("clip.mp4"));
        QVERIFY(!clip.isEmpty());

        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr,
                                      CaptureFileOps::systemOps());
        QCOMPARE(service.commitClip(clip, QStringLiteral("Test Game"), QString()),
                 CaptureCommitOutcome::Indexed);
    }

    // The case the user reported as "the clip is gone": the export succeeded and
    // the library refused it. The file is real, so the answer must not be a
    // plain failure.
    void rejectedRowWithFileOnDiskIsMediaOnly()
    {
        Library lib;
        QVERIFY(lib.open());
        const QString clip = lib.writeFile(QStringLiteral("clip.mp4"));
        QVERIFY(!clip.isEmpty());
        QVERIFY(lib.refuseInserts());

        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr,
                                      CaptureFileOps::systemOps());
        QCOMPARE(service.commitClip(clip, QStringLiteral("Test Game"), QString()),
                 CaptureCommitOutcome::MediaOnly);
        QVERIFY(QFile::exists(clip));
    }

    // Screenshots take the same route, so they get the same answer.
    void rejectedScreenshotRowIsMediaOnly()
    {
        Library lib;
        QVERIFY(lib.open());
        const QString shot = lib.writeFile(QStringLiteral("shot.png"));
        QVERIFY(!shot.isEmpty());
        QVERIFY(lib.refuseInserts());

        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr,
                                      CaptureFileOps::systemOps());
        QCOMPARE(service.commitCapture(shot, QStringLiteral("screenshot"),
                                       QStringLiteral("Test Game")),
                 CaptureCommitOutcome::MediaOnly);
    }

    // Neither store has it: promising the user a file in their captures folder
    // would send them looking for nothing.
    void rejectedRowWithNoFileIsFailed()
    {
        Library lib;
        QVERIFY(lib.open());
        const QString missing = lib.dir.filePath(QStringLiteral("never-written.mp4"));
        QVERIFY(!QFile::exists(missing));
        QVERIFY(lib.refuseInserts());

        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr,
                                      CaptureFileOps::systemOps());
        QCOMPARE(service.commitClip(missing, QStringLiteral("Test Game"), QString()),
                 CaptureCommitOutcome::Failed);
    }

    // insertCapture refuses duplicates, so a file the scanner indexed first
    // comes back as a rejected insert. It is in the library all the same, and
    // saying otherwise would be a false alarm.
    void alreadyIndexedFileIsNotReportedAsMissing()
    {
        Library lib;
        QVERIFY(lib.open());
        const QString clip = lib.writeFile(QStringLiteral("clip.mp4"));
        QVERIFY(!clip.isEmpty());

        CaptureLibraryService service(lib.db.get(), lib.model.get(), nullptr,
                                      CaptureFileOps::systemOps());
        QCOMPARE(service.commitClip(clip, QStringLiteral("Test Game"), QString()),
                 CaptureCommitOutcome::Indexed);
        QCOMPARE(service.commitClip(clip, QStringLiteral("Test Game"), QString()),
                 CaptureCommitOutcome::Indexed);
    }

    // A scan can list the file first as an Imported row, and the commit then
    // publishes it as a GameHQ capture. Both galleries must promote that same
    // row (source role refreshes, so the tile's controls follow) without a
    // reset or a second row, while a neighbouring import stays an import.
    void scannedFirstCommitPromotesInPlaceInBothGalleries()
    {
        Library lib;
        QVERIFY(lib.open());
        const QString clip = lib.writeFile(QStringLiteral("scanned-first.mp4"));
        QVERIFY(!clip.isEmpty());
        const QString neighbour = lib.writeFile(QStringLiteral("neighbour.mp4"));
        QVERIFY(!neighbour.isEmpty());

        const QString when = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        QVERIFY(lib.db->insertCapture(clip, QStringLiteral("video"), QStringLiteral("Test Game"), when,
                                      QStringLiteral("Imported")) > 0);
        QVERIFY(lib.db->insertCapture(neighbour, QStringLiteral("video"), QStringLiteral("Test Game"),
                                      when, QStringLiteral("Imported")) > 0);
        lib.model->refresh();

        GalleryModel overlay(lib.db.get());
        overlay.setFilter(QStringLiteral("recent"));
        QCOMPARE(lib.model->rowCount(), 2);
        QCOMPARE(overlay.rowCount(), 2);

        const QString clipKey = CaptureDatabase::storedPathKey(clip);
        const int row = lib.model->rowOf(clipKey);
        const int neighbourRow = lib.model->rowOf(CaptureDatabase::storedPathKey(neighbour));
        QVERIFY(row >= 0);
        QVERIFY(neighbourRow >= 0);
        const int id = lib.model->record(row)->id;
        const int overlayRow = overlay.rowForCapture(id);
        QVERIFY(overlayRow >= 0);
        QCOMPARE(lib.model->record(row)->source, QStringLiteral("Imported"));
        QCOMPARE(overlay.record(overlayRow)->source, QStringLiteral("Imported"));

        QSignalSpy desktopChanged(lib.model.get(), &QAbstractItemModel::dataChanged);
        QSignalSpy overlayChanged(&overlay, &QAbstractItemModel::dataChanged);
        QSignalSpy desktopReset(lib.model.get(), &QAbstractItemModel::modelReset);
        QSignalSpy overlayReset(&overlay, &QAbstractItemModel::modelReset);

        CaptureLibraryService service(lib.db.get(), lib.model.get(), &overlay,
                                      CaptureFileOps::systemOps());
        QCOMPARE(service.commitClip(clip, QStringLiteral("Test Game"), QString()),
                 CaptureCommitOutcome::Indexed);

        // Same row, same places, same count: the promotion is in place in the
        // database and in both views, and no view was reloaded.
        QCOMPARE(lib.model->rowCount(), 2);
        QCOMPARE(overlay.rowCount(), 2);
        QCOMPARE(lib.model->rowOf(clipKey), row);
        QCOMPARE(lib.model->record(row)->id, id);
        QCOMPARE(lib.model->record(row)->source, QStringLiteral("GameHQ"));
        QCOMPARE(overlay.rowForCapture(id), overlayRow);
        QCOMPARE(overlay.record(overlayRow)->source, QStringLiteral("GameHQ"));
        QCOMPARE(lib.model->data(lib.model->index(row), GalleryModel::SourceRole).toString(),
                 QStringLiteral("GameHQ"));
        QCOMPARE(overlay.data(overlay.index(overlayRow), GalleryModel::SourceRole).toString(),
                 QStringLiteral("GameHQ"));
        QCOMPARE(desktopReset.count(), 0);
        QCOMPARE(overlayReset.count(), 0);

        // One targeted notification per view naming SourceRole, so QML's
        // controls (which key off source) refresh for that tile only.
        QCOMPARE(desktopChanged.count(), 1);
        QCOMPARE(overlayChanged.count(), 1);
        QVERIFY(desktopChanged.at(0).at(2).value<QList<int>>().contains(GalleryModel::SourceRole));
        QVERIFY(overlayChanged.at(0).at(2).value<QList<int>>().contains(GalleryModel::SourceRole));

        // The neighbouring import is protected: still Imported in both views.
        QCOMPARE(lib.model->record(neighbourRow)->source, QStringLiteral("Imported"));
        const int neighbourOverlayRow = overlay.rowForCapture(lib.model->record(neighbourRow)->id);
        QVERIFY(neighbourOverlayRow >= 0);
        QCOMPARE(overlay.record(neighbourOverlayRow)->source, QStringLiteral("Imported"));
    }
};

QTEST_MAIN(TestCaptureCommitOutcome)
#include "tst_capturecommitoutcome.moc"
