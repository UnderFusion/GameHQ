// aud3-b3: CaptureScanner's own rules, without the GUI or a real capture root.
//
// tst_capturefilesync covers what a pass does to rows already in the library
// (hide, restore, settle window, coalescing). This suite pins how the scanner
// finds new captures: which roots it walks and in what order, which files
// count as media, which game and source a new row gets, and that one file is
// never indexed twice nor brought back after the user deleted it in GameHQ.
#include "config/CaptureLocations.h"
#include "core/GameIdentity.h"
#include "storage/CaptureDatabase.h"
#include "storage/CaptureScanner.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QSqlDatabase>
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

private slots:
    void init()
    {
        g_managedRoots.clear();
        dir = std::make_unique<QTemporaryDir>();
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
        QCOMPARE(rows.value(QStringLiteral("one.png")), QStringLiteral("screenshot|Game One|GameHQ"));
        QCOMPARE(rows.value(QStringLiteral("two.mp4")), QStringLiteral("video|Game Two|GameHQ"));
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
        QCOMPARE(rows.value(QStringLiteral("one.png")), QStringLiteral("screenshot|Game One|GameHQ"));
        QCOMPARE(scanner->scanAll(), 0);
        QCOMPARE(db->listCaptures(QStringLiteral("all")).size(), 1);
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
};

QTEST_GUILESS_MAIN(CaptureScannerTest)
#include "tst_capturescanner.moc"
