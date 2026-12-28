// aud3-b3: CaptureScanner's own rules, without the GUI or a real capture root.
//
// tst_capturefilesync covers what a pass does to rows already in the library
// (hide, restore, settle window, coalescing). This suite pins how the scanner
// finds new captures: which roots it walks and in what order, which files
// count as media, which game and source a new row gets, and that one file is
// never indexed twice nor brought back after the user deleted it in GameHQ.
#include "config/CaptureLocations.h"
#include "config/Paths.h"
#include "core/GameIdentity.h"
#include "core/ThumbnailCachePath.h"
#include "storage/CaptureDatabase.h"
#include "storage/CaptureScanner.h"
#include "storage/LibraryRevision.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

// The managed roots come from the test, never from the real portable or user
// capture folders: CaptureLocations is stubbed to a list the case controls.
namespace {
QStringList g_managedRoots;
}
CaptureLocations::CaptureLocations(ConfigManager* config, QObject* parent)
    : QObject(parent), m_config(config) {}
QStringList CaptureLocations::managedRoots() const { return g_managedRoots; }

class CaptureScannerTest : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> dir;
    std::unique_ptr<CaptureDatabase> db;
    std::unique_ptr<CaptureLocations> locations;
    std::unique_ptr<CaptureScanner> scanner;
    QString base;

    QString path(const QString& relative) const { return QDir::cleanPath(base + u'/' + relative); }

    static bool writeFile(const QString& file, const QByteArray& bytes = "not really media")
    {
        QDir().mkpath(QFileInfo(file).absolutePath());
        QFile out(file);
        return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size();
    }

    static bool writeImage(const QString& file)
    {
        QDir().mkpath(QFileInfo(file).absolutePath());
        QImage image(16, 9, QImage::Format_RGB32);
        image.fill(Qt::darkCyan);
        return image.save(file, "PNG");
    }

    // file name -> "type|game|source", for every live row.
    QHash<QString, QString> library() const
    {
        QHash<QString, QString> out;
        for (const CaptureRecord& r : db->listCaptures(QStringLiteral("all")))
            out.insert(QFileInfo(r.filePath).fileName(), r.type + u'|' + r.gameName + u'|' + r.source);
        return out;
    }

    int record(const QString& file, bool import = true, bool video = false)
    {
        return db->insertCapture(file, video ? QStringLiteral("video") : QStringLiteral("screenshot"),
                                 QStringLiteral("Test"), QStringLiteral("2026-01-01T00:00:00"),
                                 import ? QStringLiteral("Imported") : QStringLiteral("GameHQ"));
    }

    ImportedCaptureCleanup::Result cleanupImports(const ImportedCaptureCleanup::Request& request)
    {
        const std::atomic_bool canceled{false};
        return ImportedCaptureCleanup::run(db->filePath(), g_managedRoots, path(QStringLiteral("thumbs")),
                                           request, canceled);
    }

private slots:
    void init()
    {
        g_managedRoots.clear();
        dir = std::make_unique<QTemporaryDir>(QDir(QCoreApplication::applicationDirPath())
              .filePath(QStringLiteral("library-test-XXXXXX")));
        QVERIFY(dir->isValid());
        base = QDir::cleanPath(dir->path());
        db = std::make_unique<CaptureDatabase>(dir->filePath(QStringLiteral("gamehq.db")));
        QVERIFY(db->open());
        locations = std::make_unique<CaptureLocations>(nullptr);
        scanner = std::make_unique<CaptureScanner>(db.get(), locations.get(),
                                                   dir->filePath(QStringLiteral("thumbs")));
    }

    void cleanup()
    {
        scanner.reset();
        locations.reset();
        db.reset();
        QSqlDatabase::removeDatabase(QStringLiteral("gamehq"));
        dir.reset();
        g_managedRoots.clear();
    }

    void rootsPutManagedFirstAndDropDuplicates()
    {
        g_managedRoots = {path(QStringLiteral("Managed")),
                          QDir::toNativeSeparators(path(QStringLiteral("Managed"))) + u'\\',
                          QString(), QStringLiteral("   "),
                          path(QStringLiteral("Second"))};
        QVERIFY(db->addWatchedFolder(path(QStringLiteral("MANAGED")), QStringLiteral("Imported")));
        QVERIFY(db->addWatchedFolder(path(QStringLiteral("Watched")), QStringLiteral("Imported")));

        const QVector<CaptureScanner::Root> roots = scanner->roots();
        QCOMPARE(roots.size(), 3);
        QCOMPARE(roots[0].path, path(QStringLiteral("Managed")));
        QCOMPARE(roots[0].source, QStringLiteral("GameHQ"));
        QCOMPARE(roots[1].path, path(QStringLiteral("Second")));
        QCOMPARE(roots[1].source, QStringLiteral("GameHQ"));
        QCOMPARE(roots[2].path, path(QStringLiteral("Watched")));
        QCOMPARE(roots[2].source, QStringLiteral("Imported"));
        for (const CaptureScanner::Root& root : roots)
            QVERIFY2(!root.path.contains(u'\\'), qPrintable(root.path));

        // Without CaptureLocations only the watched folders are roots.
        CaptureScanner watchedOnly(db.get(), nullptr, dir->filePath(QStringLiteral("thumbs")));
        const QVector<CaptureScanner::Root> imported = watchedOnly.roots();
        QCOMPARE(imported.size(), 2);
        for (const CaptureScanner::Root& root : imported)
            QCOMPARE(root.source, QStringLiteral("Imported"));
    }

    void onlyMediaSuffixesAreIndexed()
    {
        const QString root = path(QStringLiteral("Imported"));
        QVERIFY(db->addWatchedFolder(root, QStringLiteral("Imported")));
        const QStringList screenshots{QStringLiteral("a.png"), QStringLiteral("b.JPG"),
                                      QStringLiteral("c.jpeg"), QStringLiteral("d.bmp"),
                                      QStringLiteral("e.webp")};
        const QStringList videos{QStringLiteral("f.mp4"), QStringLiteral("g.MKV"),
                                 QStringLiteral("h.mov"), QStringLiteral("i.avi"),
                                 QStringLiteral("j.webm")};
        const QStringList ignored{QStringLiteral("notes.txt"), QStringLiteral("anim.gif"),
                                  QStringLiteral("k.mp4.part"), QStringLiteral("desktop.ini"),
                                  QStringLiteral("no-suffix")};
        for (const QStringList* names : {&screenshots, &videos, &ignored}) {
            for (const QString& name : *names)
                QVERIFY(writeFile(root + QStringLiteral("/Game/") + name));
        }

        QCOMPARE(scanner->scanAll(), int(screenshots.size() + videos.size()));
        const QHash<QString, QString> rows = library();
        QCOMPARE(rows.size(), screenshots.size() + videos.size());
        for (const QString& name : screenshots)
            QVERIFY2(rows.value(name).startsWith(QStringLiteral("screenshot|")), qPrintable(name));
        for (const QString& name : videos)
            QVERIFY2(rows.value(name).startsWith(QStringLiteral("video|")), qPrintable(name));
        for (const QString& name : ignored)
            QVERIFY2(!rows.contains(name), qPrintable(name));
    }

    void newRowsGetTheirGameAndSourceFromTheirRoot()
    {
        const QString managed = path(QStringLiteral("Managed"));
        const QString watched = path(QStringLiteral("Watched"));
        g_managedRoots = {managed};
        QVERIFY(db->addWatchedFolder(watched, QStringLiteral("Imported")));
        QVERIFY(writeImage(managed + QStringLiteral("/Game One/Screenshots/one.png")));
        QVERIFY(writeFile(managed + QStringLiteral("/Game Two/Clips/two.mp4")));
        QVERIFY(writeImage(watched + QStringLiteral("/Loose Game/three.png")));
        QVERIFY(writeImage(watched + QStringLiteral("/four.png")));

        QCOMPARE(scanner->scanAll(), 4);
        const QHash<QString, QString> rows = library();
        QCOMPARE(rows.value(QStringLiteral("one.png")), QStringLiteral("screenshot|Game One|Imported"));
        QCOMPARE(rows.value(QStringLiteral("two.mp4")), QStringLiteral("video|Game Two|Imported"));
        QCOMPARE(rows.value(QStringLiteral("three.png")), QStringLiteral("screenshot|Loose Game|Imported"));
        // Directly in a root: no game folder to read, the shared fallback name.
        QCOMPARE(rows.value(QStringLiteral("four.png")),
                 QStringLiteral("screenshot|%1|Imported")
                     .arg(GameIdentity::inferFromPath(watched, watched + QStringLiteral("/four.png"))));
        QCOMPARE(GameIdentity::inferFromPath(watched, watched + QStringLiteral("/four.png")),
                 QStringLiteral("Unknown Game"));
    }

    void aDecodableScreenshotGetsAThumbnail()
    {
        const QString root = path(QStringLiteral("Imported"));
        QVERIFY(db->addWatchedFolder(root, QStringLiteral("Imported")));
        QVERIFY(writeImage(root + QStringLiteral("/Game/real.png")));
        QVERIFY(writeFile(root + QStringLiteral("/Game/broken.png")));
        QCOMPARE(scanner->scanAll(), 2);
        const QString thumbs = QDir::cleanPath(dir->filePath(QStringLiteral("thumbs")));
        for (const CaptureRecord& r : db->listCaptures(QStringLiteral("all"))) {
            if (QFileInfo(r.filePath).fileName() == QLatin1String("real.png")) {
                QVERIFY(!r.thumbnailPath.isEmpty());
                QVERIFY(QFileInfo::exists(r.thumbnailPath));
                QVERIFY2(QDir::cleanPath(r.thumbnailPath).startsWith(thumbs, Qt::CaseInsensitive),
                         qPrintable(r.thumbnailPath));
            } else {
                // Undecodable: still indexed, just without a thumbnail.
                QVERIFY(r.thumbnailPath.isEmpty());
            }
        }
    }

    void aFileUnderNestedRootsIsIndexedOnce()
    {
        const QString managed = path(QStringLiteral("Managed"));
        g_managedRoots = {managed};
        // The user also watches a folder inside the managed root.
        QVERIFY(db->addWatchedFolder(managed + QStringLiteral("/Game One"), QStringLiteral("Imported")));
        QVERIFY(writeImage(managed + QStringLiteral("/Game One/Screenshots/one.png")));

        QCOMPARE(scanner->scanAll(), 1);
        const QHash<QString, QString> rows = library();
        QCOMPARE(rows.size(), 1);
        // The managed root is walked first, so it names the game and source.
        QCOMPARE(rows.value(QStringLiteral("one.png")), QStringLiteral("screenshot|Game One|Imported"));
        QCOMPARE(scanner->scanAll(), 0);
        QCOMPARE(db->listCaptures(QStringLiteral("all")).size(), 1);
    }

    void failedSliceIsRetriedOnceOnNextPass()
    {
        const QString root = path(QStringLiteral("Retry"));
        QVERIFY(db->addWatchedFolder(root, QStringLiteral("Imported")));
        QVERIFY(writeImage(root + QStringLiteral("/a.png")));
        QVERIFY(writeImage(root + QStringLiteral("/b.png")));
        QSqlQuery q(QSqlDatabase::database(QStringLiteral("gamehq")));
        QVERIFY(q.exec(QStringLiteral("CREATE TRIGGER reject_second BEFORE INSERT ON captures "
                                      "WHEN (SELECT count(*) FROM captures)=1 "
                                      "BEGIN SELECT RAISE(ABORT,'fail'); END")));
        auto result = scanner->reconcile({root}, 0);
        QVERIFY(result.failed);
        QCOMPARE(result.added, 0);
        QVERIFY(db->listCaptures(QStringLiteral("all")).isEmpty());
        QVERIFY(q.exec(QStringLiteral("DROP TRIGGER reject_second")));
        QCOMPARE(scanner->scanAll(), 2);
        QCOMPARE(scanner->scanAll(), 0);
    }

    void aCaptureDeletedInGameHqIsNotResurrected()
    {
        const QString root = path(QStringLiteral("Imported"));
        QVERIFY(db->addWatchedFolder(root, QStringLiteral("Imported")));
        QVERIFY(writeImage(root + QStringLiteral("/Game/keep.png")));
        QVERIFY(writeImage(root + QStringLiteral("/Game/gone.png")));
        QCOMPARE(scanner->scanAll(), 2);
        int goneId = -1;
        for (const CaptureRecord& r : db->listCaptures(QStringLiteral("all"))) {
            if (QFileInfo(r.filePath).fileName() == QLatin1String("gone.png"))
                goneId = r.id;
        }
        QVERIFY(goneId >= 0);
        QVERIFY(db->deleteCapture(goneId));   // tombstoned; the file is still on disk

        QCOMPARE(scanner->scanAll(), 0);
        const CaptureScanner::Delta delta = scanner->reconcile({root}, 0);
        QCOMPARE(delta.added, 0);
        QCOMPARE(delta.restored, 0);
        const QHash<QString, QString> rows = library();
        QCOMPARE(rows.size(), 1);
        QVERIFY(rows.contains(QStringLiteral("keep.png")));
    }

    void aMissingRootIsSkippedAndAReconcileOutsideTheRootsDoesNothing()
    {
        const QString present = path(QStringLiteral("Present"));
        g_managedRoots = {path(QStringLiteral("Not There"))};
        QVERIFY(db->addWatchedFolder(present, QStringLiteral("Imported")));
        QVERIFY(writeImage(present + QStringLiteral("/Game/a.png")));
        QCOMPARE(scanner->scanAll(), 1);

        QVERIFY(writeImage(present + QStringLiteral("/Game/b.png")));
        const CaptureScanner::Delta outside = scanner->reconcile({path(QStringLiteral("Elsewhere"))}, 0);
        QVERIFY(!outside.changed());
        QVERIFY(!outside.deferred);
        QCOMPARE(db->listCaptures(QStringLiteral("all")).size(), 1);
        // Root paths compare case-insensitively, as Windows paths do.
        QCOMPARE(scanner->reconcile({present.toUpper()}, 0).added, 1);
        QCOMPARE(db->listCaptures(QStringLiteral("all")).size(), 2);
    }

    void automaticCleanup_data()
    {
        QTest::addColumn<bool>("enabled");
        QTest::newRow("off") << false;
        QTest::newRow("on") << true;
    }

    void automaticCleanup()
    {
        using namespace ImportedCaptureCleanup;
        QFETCH(bool, enabled);
        const QString root = path(QStringLiteral("Imports"));
        const QString drop = root + QStringLiteral("/drop.png");
        const QString favorite = root + QStringLiteral("/favorite.png");
        const QString nested = root + QStringLiteral("/Nested/keep.png");
        const QString managed = root + QStringLiteral("/Managed/owned.png");
        const QString gamehq = root + QStringLiteral("/gamehq.png");
        const QString sibling = path(QStringLiteral("ImportsOld/keep.png"));
        g_managedRoots = {root + QStringLiteral("/Managed")};
        QVERIFY(db->addWatchedFolder(root, QStringLiteral("Imported")));
        QVERIFY(db->addWatchedFolder(root + QStringLiteral("/NESTED"), QStringLiteral("Imported")));
        QVERIFY(writeFile(drop, "original"));
        QVERIFY(record(drop) > 0);
        const int favoriteId = record(favorite);
        QVERIFY(favoriteId > 0 && db->setFavorite(favoriteId, true));
        QVERIFY(record(nested) > 0);
        QVERIFY(record(managed) > 0);
        QVERIFY(record(gamehq, false) > 0);
        QVERIFY(record(sibling) > 0);

        Request request{Kind::Unwatch, QDir::toNativeSeparators(root.toUpper()), enabled, true, {}};
        const Result result = cleanupImports(request);
        QCOMPARE(result.status, Status::Ok);
        QVERIFY(result.unwatched);
        QCOMPARE(result.removed, enabled ? 1 : 0);
        QCOMPARE(db->hasCapture(drop), !enabled);
        for (const QString& file : {favorite, nested, managed, gamehq, sibling})
            QVERIFY2(db->hasCapture(file), qPrintable(file));
        QFile original(drop);
        QVERIFY(original.open(QIODevice::ReadOnly));
        QCOMPARE(original.readAll(), QByteArray("original"));
        QCOMPARE(db->watchedFolders().size(), 1);
    }

    void historicalImportsAndTombstonesCanBeReimported()
    {
        using namespace ImportedCaptureCleanup;
        const QString root = path(QStringLiteral("Unwatched"));
        const QString drop = root + QStringLiteral("/drop.png");
        const QString tombstone = root + QStringLiteral("/hidden.png");
        const QString shared = root + QStringLiteral("/shared.png");
        const QString external = root + QStringLiteral("/external.png");
        const QString outsideThumb = root + QStringLiteral("/not-our-thumbnail.bin");
        const QString favorite = root + QStringLiteral("/favorite.mp4");
        const QString offline = path(QStringLiteral("Offline/folder/keep.png"));
        QVERIFY(db->addWatchedFolder(path(QStringLiteral("OFFLINE")), QStringLiteral("Imported")));
        QVERIFY(record(offline) > 0);
        for (const QString& file : {drop, tombstone, shared, external, favorite, outsideThumb})
            QVERIFY(writeImage(file));
        const int first = record(drop);
        const int hidden = record(tombstone);
        const int sharedId = record(shared);
        const int externalId = record(external);
        const int favoriteId = record(favorite, true, true);
        QVERIFY(first > 0 && hidden > 0 && sharedId > 0 && externalId > 0 && favoriteId > 0);
        QVERIFY(db->deleteCapture(hidden));
        QVERIFY(db->setFavorite(favoriteId, true));
        const QString ownedThumb = ThumbnailCachePath::forSource(drop, path(QStringLiteral("thumbs")));
        const QString sharedThumb = ThumbnailCachePath::forSource(shared, path(QStringLiteral("thumbs")));
        QVERIFY(writeFile(ownedThumb));
        QVERIFY(writeFile(sharedThumb));
        QVERIFY(db->setThumbnail(first, ownedThumb));
        QVERIFY(db->setThumbnail(sharedId, sharedThumb));
        QVERIFY(db->setThumbnail(favoriteId, sharedThumb));
        QVERIFY(db->setThumbnail(externalId, outsideThumb));

        const Result before = cleanupImports({});
        QCOMPARE(before.status, Status::Ok);
        QCOMPARE(before.screenshots, 4);
        QCOMPARE(before.videos, 0);
        QCOMPARE(before.favoriteVideos, 1);
        Request apply{Kind::Manual, {}, false, false, before.previewToken};
        const Result done = cleanupImports(apply);
        QCOMPARE(done.status, Status::Ok);
        QCOMPARE(done.removed, 4);
        QVERIFY(!QFile::exists(ownedThumb));
        QVERIFY(QFile::exists(sharedThumb));
        QVERIFY(QFile::exists(outsideThumb));
        for (const QString& file : {drop, tombstone, shared, external})
            QVERIFY(QFile::exists(file) && !db->hasCapture(file));
        QVERIFY(db->hasCapture(favorite));
        QVERIFY(db->hasCapture(offline));

        QVERIFY(db->addWatchedFolder(root, QStringLiteral("Imported")));
        QCOMPARE(scanner->scanAll(), 4);
        QVERIFY(db->hasCapture(tombstone));
        QCOMPARE(db->thumbnailForCapture(drop), ownedThumb);
    }

    void repairedPortableImportsStayProtected()
    {
        using namespace ImportedCaptureCleanup;
        const QString currentRoot = Paths::capturesRoot();
        QVERIFY(QDir().mkpath(currentRoot));
        QTemporaryDir moved(QDir(currentRoot).filePath(QStringLiteral("moved-import-XXXXXX")));
        QVERIFY(moved.isValid());
        const QString historical = path(QStringLiteral("old/Captures/")
                                        + QFileInfo(moved.path()).fileName());
        const QString oldMedia = historical + QStringLiteral("/nested/one.png");
        const QString newMedia = moved.filePath(QStringLiteral("nested/one.png"));
        QVERIFY(writeImage(newMedia));
        const int id = record(oldMedia);
        QVERIFY(id > 0);
        QSqlQuery query(QSqlDatabase::database(QStringLiteral("gamehq")));
        QVERIFY(query.prepare(QStringLiteral("UPDATE captures SET file_path = ? WHERE id = ?")));
        query.addBindValue(oldMedia);
        query.addBindValue(id);
        QVERIFY(query.exec());
        query.finish();
        QCOMPARE(Paths::MovedPathRepairer().repair(oldMedia), newMedia);

        g_managedRoots = {currentRoot};
        const auto managed = cleanupImports({});
        QCOMPARE(managed.status, Status::Ok);
        QCOMPARE(managed.screenshots, 0);
        g_managedRoots.clear();
        QVERIFY(db->addWatchedFolder(historical, QStringLiteral("Imported")));
        QVERIFY(db->addWatchedFolder(moved.filePath(QStringLiteral("nested")), QStringLiteral("Imported")));
        QCOMPARE(cleanupImports({}).screenshots, 0);

        // The removed folder's displayed path is already repaired. The
        // remaining nested watch must still protect the legacy absolute row.
        const auto parent = cleanupImports({Kind::Unwatch, moved.path(), true, false, {}});
        QCOMPARE(parent.status, Status::Ok);
        QCOMPARE(parent.removed, 0);
        QVERIFY(db->captureIndex().contains(oldMedia));
        const auto last = cleanupImports({Kind::Unwatch, moved.filePath(QStringLiteral("nested")), true, false, {}});
        QCOMPARE(last.status, Status::Ok);
        QCOMPARE(last.removed, 1);
        QVERIFY(!db->captureIndex().contains(oldMedia));
        QVERIFY(QFile::exists(newMedia));
    }

    void favoriteOptInRequiresAnUpToDatePreview()
    {
        using namespace ImportedCaptureCleanup;
        const QString file = path(QStringLiteral("Unwatched/video.mp4"));
        const int id = record(file, true, true);
        QVERIFY(id > 0);
        const Result preview = cleanupImports({});
        QCOMPARE(preview.videos, 1);
        QVERIFY(db->setFavorite(id, true));
        Request apply{Kind::Manual, {}, false, true, preview.previewToken};
        const Result stale = cleanupImports(apply);
        QCOMPARE(stale.status, Status::PreviewChanged);
        QVERIFY(db->hasCapture(file));
        QCOMPARE(stale.favoriteVideos, 1);
        apply.previewToken = stale.previewToken;
        const quint64 commits = LibraryRevision::otherCommits();
        QCOMPARE(cleanupImports(apply).removed, 1);
        // The cleanup writes through its own connection and must say so.
        QVERIFY(LibraryRevision::otherCommits() > commits);
        QVERIFY(!db->hasCapture(file));
    }

    void aDatabaseFailureRollsBackUnwatchAndKeepsTheCache()
    {
        using namespace ImportedCaptureCleanup;
        const QString root = path(QStringLiteral("Watch"));
        const QString media = root + QStringLiteral("/one.png");
        const QString thumb = ThumbnailCachePath::forSource(media, path(QStringLiteral("thumbs")));
        QVERIFY(writeImage(media));
        QVERIFY(writeFile(thumb));
        QVERIFY(db->addWatchedFolder(root, QStringLiteral("Imported")));
        const int id = record(media);
        QVERIFY(id > 0 && db->setThumbnail(id, thumb));
        QSqlQuery query(QSqlDatabase::database(QStringLiteral("gamehq")));
        QVERIFY(query.exec(QStringLiteral("CREATE TRIGGER reject_cleanup BEFORE DELETE ON captures "
                                          "BEGIN SELECT RAISE(ABORT, 'fixture rejects delete'); END")));
        QCOMPARE(cleanupImports({Kind::Unwatch, root, true, false, {}}).status, Status::Failed);
        QVERIFY(db->hasCapture(media));
        QCOMPARE(db->watchedFolders(), QStringList{root});
        QVERIFY(QFile::exists(thumb));
        QVERIFY(QFile::exists(media));
    }

    void queuedCleanupWaitsForScanAndPreventsRecreation()
    {
        using namespace ImportedCaptureCleanup;
        const QString root = path(QStringLiteral("Watch"));
        const QString media = root + QStringLiteral("/one.png");
        QVERIFY(db->addWatchedFolder(root, QStringLiteral("Imported")));
        QVERIFY(writeImage(media));
        int scans = 0;
        connect(scanner.get(), &CaptureScanner::scanFinished, this, [&](int) { ++scans; });
        scanner->scanAllAsync();
        QVERIFY(scanner->scanInProgress());
        std::optional<Result> done;
        QVERIFY(scanner->importCleanup({Kind::Unwatch, root, true, false, {}},
                                       [&](const Result& result) { done = result; }));
        scanner->scanAllAsync();
        QTRY_VERIFY(done.has_value());
        QTRY_COMPARE(scans, 2);
        QCOMPARE(done->status, Status::Ok);
        QCOMPARE(done->removed, 1);
        QVERIFY(!db->hasCapture(media));
        QVERIFY(QFile::exists(media));
        QVERIFY(!QFile::exists(ThumbnailCachePath::forSource(media, path(QStringLiteral("thumbs")))));
    }

    void aLargeCleanupDoesNotNeedAnUnboundedSqlParameterList()
    {
        using namespace ImportedCaptureCleanup;
        constexpr int count = 6000;
        QVERIFY(db->beginWriteBatch());
        QSqlQuery query(QSqlDatabase::database(QStringLiteral("gamehq")));
        QVERIFY(query.prepare(QStringLiteral("INSERT INTO captures(file_path,type,created_at,source) "
                                             "VALUES (?, 'screenshot','2026','Imported')")));
        for (int i = 0; i < count; ++i) {
            query.bindValue(0, CaptureDatabase::storedPathKey(path(QStringLiteral("Old/%1.png").arg(i))));
            QVERIFY(query.exec());
        }
        query.finish();
        QVERIFY(db->commitWriteBatch());
        const Result preview = cleanupImports({});
        QCOMPARE(preview.screenshots, count);
        QCOMPARE(cleanupImports({Kind::Manual, {}, false, false, preview.previewToken}).removed, count);
        QVERIFY(db->captureIndex().isEmpty());
    }
};

QTEST_GUILESS_MAIN(CaptureScannerTest)
#include "tst_capturescanner.moc"
