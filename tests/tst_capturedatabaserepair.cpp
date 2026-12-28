#include "config/Paths.h"
#include "core/GameIdentity.h"
#include "storage/CaptureDatabase.h"
#include "storage/LibraryRevision.h"
#include "storage/CaptureDatabase_RepairPlan.h"
#include "storage/GameRowRepair.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>
#include <QVariant>
#include <QtEndian>

// CaptureDatabase::migrate() runs the whole startup repair pass inside one
// transaction, so a failure part-way through must leave the library exactly as
// it was found — no half-merged game rows, and above all no "repairs done"
// marker, which would make the pass skip forever instead of retrying.
//
// Reasoning about that is not enough, so each test here injects a real failure
// at one durable step with a SQLite trigger that raises ABORT, then checks the
// database is byte-for-byte the state it had before the failed start.
class TestCaptureDatabaseRepair : public QObject
{
    Q_OBJECT

private:
    // A throwaway connection to the same file CaptureDatabase used, so the test
    // can plant triggers and inspect rows CaptureDatabase's own API never
    // exposes.
    struct RawConnection
    {
        QString name;
        QSqlDatabase db;

        explicit RawConnection(const QString& path)
            : name(QUuid::createUuid().toString())
        {
            db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
            db.setDatabaseName(path);
        }
        ~RawConnection()
        {
            db = QSqlDatabase();
            QSqlDatabase::removeDatabase(name);
        }
    };

    static bool exec(QSqlDatabase& db, const QString& sql)
    {
        QSqlQuery q(db);
        if (q.exec(sql))
            return true;
        qWarning() << "test setup failed:" << sql << q.lastError().text();
        return false;
    }

    static int insertGame(QSqlDatabase& db, const QString& displayName, const QString& iconPath)
    {
        QSqlQuery q(db);
        q.prepare(QStringLiteral(
            "INSERT INTO games (display_name, icon_path, created_at) VALUES (:n, :i, 'now')"));
        q.bindValue(QStringLiteral(":n"), displayName);
        q.bindValue(QStringLiteral(":i"), iconPath);
        return q.exec() ? q.lastInsertId().toInt() : -1;
    }

    static int insertCapture(QSqlDatabase& db, const QString& filePath, int gameId)
    {
        QSqlQuery q(db);
        q.prepare(QStringLiteral(
            "INSERT INTO captures (file_path, type, game_id, created_at, source) "
            "VALUES (:p, 'screenshot', :g, 'now', 'GameHQ')"));
        q.bindValue(QStringLiteral(":p"), filePath);
        q.bindValue(QStringLiteral(":g"), gameId);
        return q.exec() ? q.lastInsertId().toInt() : -1;
    }

    static QString iconPathFor(QSqlDatabase& db, int gameId)
    {
        QSqlQuery q(db);
        q.prepare(QStringLiteral("SELECT icon_path FROM games WHERE id = :id"));
        q.bindValue(QStringLiteral(":id"), gameId);
        return q.exec() && q.next() ? q.value(0).toString() : QString();
    }

    static int gameIdForCapture(QSqlDatabase& db, int captureId)
    {
        QSqlQuery q(db);
        q.prepare(QStringLiteral("SELECT game_id FROM captures WHERE id = :id"));
        q.bindValue(QStringLiteral(":id"), captureId);
        return q.exec() && q.next() ? q.value(0).toInt() : -1;
    }

    static int gameCount(QSqlDatabase& db)
    {
        QSqlQuery q(QStringLiteral("SELECT COUNT(*) FROM games"), db);
        return q.next() ? q.value(0).toInt() : -1;
    }

    // Empty when the key is absent, which is what "the marker was not written"
    // looks like from the next start's point of view.
    static QString settingValue(QSqlDatabase& db, const QString& key)
    {
        QSqlQuery q(db);
        q.prepare(QStringLiteral("SELECT value FROM settings WHERE key = :k"));
        q.bindValue(QStringLiteral(":k"), key);
        return q.exec() && q.next() ? q.value(0).toString() : QString();
    }

    static bool clearSetting(QSqlDatabase& db, const QString& key)
    {
        QSqlQuery q(db);
        q.prepare(QStringLiteral("DELETE FROM settings WHERE key = :k"));
        q.bindValue(QStringLiteral(":k"), key);
        return q.exec();
    }

    // Makes the next write to `key` fail the way a disk error or a constraint
    // violation would. Both trigger kinds are needed because the production
    // code writes sentinels with an upsert.
    static bool failWritesToSetting(QSqlDatabase& db, const QString& key)
    {
        return exec(db, QStringLiteral(
                    "CREATE TRIGGER fail_setting_insert BEFORE INSERT ON settings "
                    "WHEN NEW.key = '%1' "
                    "BEGIN SELECT RAISE(ABORT, 'injected sentinel failure'); END").arg(key))
            && exec(db, QStringLiteral(
                    "CREATE TRIGGER fail_setting_update BEFORE UPDATE ON settings "
                    "WHEN NEW.key = '%1' "
                    "BEGIN SELECT RAISE(ABORT, 'injected sentinel failure'); END").arg(key));
    }

    // SQLite's file change counter: moves with every committed write.
    static quint32 changeCounter(const QString& dbPath)
    {
        QFile file(dbPath);
        if (!file.open(QIODevice::ReadOnly) || !file.seek(24))
            return 0;
        const QByteArray bytes = file.read(4);
        return bytes.size() == 4 ? qFromBigEndian<quint32>(bytes.constData()) : 0;
    }

    static bool writeFile(const QString& path, const QByteArray& bytes)
    {
        QDir().mkpath(QFileInfo(path).path());
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    }

    static QStringList gameNames(QSqlDatabase& db)
    {
        QStringList names;
        QSqlQuery q(QStringLiteral("SELECT display_name FROM games ORDER BY display_name"), db);
        while (q.next())
            names.append(q.value(0).toString());
        return names;
    }

    static QString sourceOf(QSqlDatabase& db, int captureId)
    {
        QSqlQuery q(db);
        q.prepare(QStringLiteral("SELECT source FROM captures WHERE id = :id"));
        q.bindValue(QStringLiteral(":id"), captureId);
        return q.exec() && q.next() ? q.value(0).toString() : QString();
    }

    // A library with one capture's game, one row for each reason to stay, and
    // `unused` rows a browser left behind. Returns the names that must survive.
    static QStringList fillWithUnusedGames(const QString& dbPath, const QTemporaryDir& dir,
                                           int unused, QStringList* pins)
    {
        const QString presetExe = dir.filePath(QStringLiteral("Preset.exe"));
        const QString pinnedExe = dir.filePath(QStringLiteral("Pinned.exe"));
        writeFile(presetExe, "MZ");
        writeFile(pinnedExe, "MZ");
        {
            CaptureDatabase db(dbPath);
            if (!db.open())
                return {};
            const QString preset = db.createMappingPreset(QStringLiteral("controller"),
                                                          QStringLiteral("For game"));
            db.setMappingAssignment(QStringLiteral("controller"), QStringLiteral("game"),
                                    presetExe, preset);
        }
        RawConnection raw(dbPath);
        if (!raw.db.open() || !raw.db.transaction())
            return {};
        insertCapture(raw.db, dir.filePath(QStringLiteral("live.png")),
                      insertGame(raw.db, QStringLiteral("Live"), QString()));
        const int deleted = insertCapture(raw.db, dir.filePath(QStringLiteral("gone.png")),
                                          insertGame(raw.db, QStringLiteral("Deleted capture"), QString()));
        exec(raw.db, QStringLiteral("UPDATE captures SET deleted_at = 'now' WHERE id = %1").arg(deleted));
        const int pinnedById = insertGame(raw.db, QStringLiteral("Pinned by id"), QString());
        const int cached = insertGame(raw.db, QStringLiteral("Cached by preset"), QString());
        exec(raw.db, QStringLiteral("UPDATE mapping_assignments SET game_row_id = %1").arg(cached));
        QSqlQuery q(raw.db);
        q.prepare(QStringLiteral("INSERT INTO games (display_name, executable_path, created_at) "
                                 "VALUES (:n, :e, 'now')"));
        const auto add = [&q](const QString& name, const QString& exe) {
            q.bindValue(QStringLiteral(":n"), name);
            q.bindValue(QStringLiteral(":e"), exe);
            return q.exec();
        };
        // Spelled differently from the stored keys on purpose.
        add(QStringLiteral("Preset"), QDir::toNativeSeparators(presetExe).toUpper());
        add(QStringLiteral("Pinned"), QDir::toNativeSeparators(pinnedExe));
        for (int i = 0; i < unused; ++i)
            add(QStringLiteral("Page %1 - Brave").arg(i), QStringLiteral("C:/Program Files/brave.exe"));
        // Same file name as a preset's game, but another program.
        add(QStringLiteral("Namesake"), QStringLiteral("C:/Elsewhere/Preset.exe"));
        if (!raw.db.commit())
            return {};
        *pins = { QStringLiteral("id:%1").arg(pinnedById), GameIdentity::executableKey(pinnedExe) };
        return { QStringLiteral("Cached by preset"), QStringLiteral("Deleted capture"),
                 QStringLiteral("Live"), QStringLiteral("Pinned"), QStringLiteral("Pinned by id"),
                 QStringLiteral("Preset") };
    }

    // Creates a fresh database and hands back a raw connection to it, with the
    // one-time repair marker cleared so the next open runs the full pass again.
    static bool prepareDatabase(const QString& dbPath)
    {
        CaptureDatabase db(dbPath);
        return db.open();
    }

private slots:
    // Each schema step stamps `user_version = N` as its completion marker. A
    // stamp that fails to land must fail that step instead of being ignored:
    // the open used to carry on into the next step as if the version had
    // been written. A read-only file makes exactly the stamp fail here: v8 is
    // all CREATE ... IF NOT EXISTS, which a read-only connection runs as no-ops
    // once the tables exist, so the version write is the only real write.
    void aFailedSchemaStampFailsThatStep()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("stamp.db"));
        QVERIFY(prepareDatabase(dbPath));
        {
            RawConnection raw(dbPath);
            QVERIFY(raw.db.open());
            // Version 7: the next open runs the v8 step, whose tables already exist.
            QVERIFY(exec(raw.db, QStringLiteral("PRAGMA user_version = 7")));
        }

        const QFile::Permissions writable = QFile::permissions(dbPath);
        QVERIFY(QFile::setPermissions(dbPath, QFile::ReadOwner | QFile::ReadUser
                                                  | QFile::ReadGroup | QFile::ReadOther));
        auto restore = qScopeGuard([&] { QFile::setPermissions(dbPath, writable); });

        // The v8 step must report its own stamp failure; before the fix the
        // open went on and only v9's stamp (already checked) caught it.
        QTest::ignoreMessage(QtCriticalMsg,
                             QRegularExpression(QStringLiteral(
                                 "^DB: migration v8 could not stamp the schema version:")));
        {
            CaptureDatabase db(dbPath);
            QVERIFY(!db.open());
        }

        QVERIFY(QFile::setPermissions(dbPath, writable));
        restore.dismiss();
        RawConnection check(dbPath);
        QVERIFY(check.db.open());
        QSqlQuery q(QStringLiteral("PRAGMA user_version"), check.db);
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 7);
    }

    // The merge repoints a duplicate's captures and only then deletes the row it
    // merged away. Failing between the two used to strand those captures on a
    // game row that no longer meant anything.
    void aFailedDuplicateMergeStrandsNoCaptures()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("merge.db"));
        QVERIFY(prepareDatabase(dbPath));

        int keepId = -1;
        int dropId = -1;
        int captureId = -1;
        {
            RawConnection raw(dbPath);
            QVERIFY(raw.db.open());
            // Same identity key, so the repair pass merges them.
            keepId = insertGame(raw.db, QStringLiteral("Doom Eternal"),
                                QStringLiteral("C:/gamehq-data/icons/keep.png"));
            dropId = insertGame(raw.db, QStringLiteral("DOOM Eternal"),
                                QStringLiteral("C:/playhq-data/icons/drop.png"));
            QVERIFY(keepId > 0);
            QVERIFY(dropId > 0);
            captureId = insertCapture(raw.db, tempDir.filePath(QStringLiteral("shot.png")), dropId);
            QVERIFY(captureId > 0);
            QVERIFY(clearSetting(raw.db, QStringLiteral("internal.repairs_v1_done")));
            QVERIFY(exec(raw.db, QStringLiteral(
                "CREATE TRIGGER fail_game_delete BEFORE DELETE ON games "
                "BEGIN SELECT RAISE(ABORT, 'injected merge failure'); END")));
        }

        {
            CaptureDatabase db(dbPath);
            QVERIFY(!db.open());
        }

        RawConnection check(dbPath);
        QVERIFY(check.db.open());
        // The merge itself: both rows still there, the capture still on its
        // original game.
        QCOMPARE(gameCount(check.db), 2);
        QCOMPARE(gameIdForCapture(check.db, captureId), dropId);
        // And the brand-path rewrite from earlier in the same transaction is
        // gone too, so the failure really did undo the whole pass.
        QCOMPARE(iconPathFor(check.db, dropId), QStringLiteral("C:/playhq-data/icons/drop.png"));
        QCOMPARE(settingValue(check.db, QStringLiteral("internal.repairs_v1_done")), QString());
    }

    void laterPreferredNameSurvivesDuplicateRepair()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString path = tempDir.filePath(QStringLiteral("later-winner.db"));
        QVERIFY(prepareDatabase(path));
        int winner = -1;
        int capture = -1;
        {
            RawConnection raw(path);
            QVERIFY(raw.db.open());
            const int first = insertGame(raw.db, QStringLiteral("Game_ Edition"), QString());
            winner = insertGame(raw.db, QStringLiteral("Game: Edition"), QString());
            QVERIFY(first > 0 && winner > first);
            capture = insertCapture(raw.db, tempDir.filePath(QStringLiteral("shot.png")), first);
            QVERIFY(capture > 0);
            QVERIFY(clearSetting(raw.db, QStringLiteral("internal.repairs_v1_done")));
        }
        {
            CaptureDatabase db(path);
            QVERIFY(db.open());
        }
        RawConnection check(path);
        QVERIFY(check.db.open());
        QCOMPARE(gameCount(check.db), 1);
        QCOMPARE(gameIdForCapture(check.db, capture), winner);
    }

    // The marker is the last thing written. Failing to write it must not leave
    // the repairs it was meant to describe applied.
    void aFailedRepairMarkerRollsBackTheRepairs()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("marker.db"));
        QVERIFY(prepareDatabase(dbPath));

        int gameId = -1;
        {
            RawConnection raw(dbPath);
            QVERIFY(raw.db.open());
            gameId = insertGame(raw.db, QStringLiteral("Portal 2"),
                                QStringLiteral("C:/playhq-data/icons/portal2.png"));
            QVERIFY(gameId > 0);
            QVERIFY(clearSetting(raw.db, QStringLiteral("internal.repairs_v1_done")));
            QVERIFY(failWritesToSetting(raw.db, QStringLiteral("internal.repairs_v1_done")));
        }

        {
            CaptureDatabase db(dbPath);
            QVERIFY(!db.open());
        }

        RawConnection check(dbPath);
        QVERIFY(check.db.open());
        QCOMPARE(iconPathFor(check.db, gameId), QStringLiteral("C:/playhq-data/icons/portal2.png"));
        QCOMPARE(settingValue(check.db, QStringLiteral("internal.repairs_v1_done")), QString());
    }

    // The last durable step of the pass is the icon-format marker, which runs
    // after the repair marker was already written into the same transaction.
    // Failing there must take that earlier marker down with it, otherwise the
    // one-time repairs would be skipped forever on the next start.
    void aFailureAfterTheRepairMarkerAlsoRollsItBack()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("iconformat.db"));
        QVERIFY(prepareDatabase(dbPath));

        int gameId = -1;
        {
            RawConnection raw(dbPath);
            QVERIFY(raw.db.open());
            gameId = insertGame(raw.db, QStringLiteral("Hades"),
                                QStringLiteral("C:/playhq-data/icons/hades.png"));
            QVERIFY(gameId > 0);
            QVERIFY(clearSetting(raw.db, QStringLiteral("internal.repairs_v1_done")));
            // Stale format, so the icon refresh runs and reaches its marker.
            QVERIFY(exec(raw.db, QStringLiteral(
                "INSERT INTO settings (key, value) VALUES ('internal.icon_format', 'v0-stale') "
                "ON CONFLICT(key) DO UPDATE SET value = 'v0-stale'")));
            QVERIFY(failWritesToSetting(raw.db, QStringLiteral("internal.icon_format")));
        }

        {
            CaptureDatabase db(dbPath);
            QVERIFY(!db.open());
        }

        RawConnection check(dbPath);
        QVERIFY(check.db.open());
        QCOMPARE(iconPathFor(check.db, gameId), QStringLiteral("C:/playhq-data/icons/hades.png"));
        QCOMPARE(settingValue(check.db, QStringLiteral("internal.repairs_v1_done")), QString());
        QCOMPARE(settingValue(check.db, QStringLiteral("internal.icon_format")),
                 QStringLiteral("v0-stale"));
    }

    // The failures above must not be permanent: with the injected trigger gone,
    // the very next start completes the pass it previously rolled back.
    void theNextStartAfterAFailureCompletesTheRepairs()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("retry.db"));
        QVERIFY(prepareDatabase(dbPath));

        int gameId = -1;
        {
            RawConnection raw(dbPath);
            QVERIFY(raw.db.open());
            gameId = insertGame(raw.db, QStringLiteral("Celeste"),
                                QStringLiteral("C:/playhq-data/icons/celeste.png"));
            QVERIFY(gameId > 0);
            QVERIFY(clearSetting(raw.db, QStringLiteral("internal.repairs_v1_done")));
            QVERIFY(failWritesToSetting(raw.db, QStringLiteral("internal.repairs_v1_done")));
        }
        {
            CaptureDatabase db(dbPath);
            QVERIFY(!db.open());
        }
        {
            RawConnection raw(dbPath);
            QVERIFY(raw.db.open());
            QVERIFY(exec(raw.db, QStringLiteral("DROP TRIGGER fail_setting_insert")));
            QVERIFY(exec(raw.db, QStringLiteral("DROP TRIGGER fail_setting_update")));
        }

        {
            CaptureDatabase db(dbPath);
            QVERIFY(db.open());
        }

        RawConnection check(dbPath);
        QVERIFY(check.db.open());
        QCOMPARE(iconPathFor(check.db, gameId), QStringLiteral("C:/gamehq-data/icons/celeste.png"));
        QCOMPARE(settingValue(check.db, QStringLiteral("internal.repairs_v1_done")),
                 QStringLiteral("1"));
    }

    // Two case variants of one capture collapse to the canonical spelling. If
    // the winner is the variant that does not already hold it, the loser's
    // tombstone still does, and the UNIQUE file_path used to abort startup on
    // every launch.
    void aCaseVariantCollapseNeverBlocksStartup()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("collide.db"));
        QVERIFY(prepareDatabase(dbPath));

        const QString lower = tempDir.filePath(QStringLiteral("shot.png"));
        const QString upper = tempDir.filePath(QStringLiteral("SHOT.png"));
        const QString thumb = tempDir.filePath(QStringLiteral("thumb.png"));
        {
            QFile file(thumb);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("png");
        }
        int lowerId = -1;
        int upperId = -1;
        {
            RawConnection raw(dbPath);
            QVERIFY(raw.db.open());
            lowerId = insertCapture(raw.db, lower, -1);
            upperId = insertCapture(raw.db, upper, -1);
            QVERIFY(lowerId > 0 && upperId > 0);
            // The thumbnail makes the second row the winner.
            QVERIFY(exec(raw.db, QStringLiteral("UPDATE captures SET thumbnail_path = '%1', "
                                                "is_favorite = 0 WHERE id = %2")
                                     .arg(thumb).arg(upperId)));
            QVERIFY(exec(raw.db, QStringLiteral("UPDATE captures SET is_favorite = 1 WHERE id = %1")
                                     .arg(lowerId)));
        }

        for (int launch = 0; launch < 2; ++launch) {
            CaptureDatabase db(dbPath);
            QVERIFY2(db.open(), qPrintable(QStringLiteral("launch %1").arg(launch)));
        }

        RawConnection check(dbPath);
        QVERIFY(check.db.open());
        QSqlQuery q(check.db);
        QVERIFY(q.exec(QStringLiteral(
            "SELECT id, file_path, is_favorite, thumbnail_path FROM captures WHERE deleted_at IS NULL")));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), upperId);
        QCOMPARE(q.value(1).toString().compare(lower, Qt::CaseInsensitive), 0);
        QCOMPARE(q.value(2).toInt(), 1);   // the loser's favorite survives the merge
        QVERIFY(!q.value(3).toString().isEmpty());
        QVERIFY(!q.next());
    }

    // The repair pass used to rewrite every row at every start.
    void anUnchangedLibraryStartsWithoutAWrite()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("large.db"));
        QVERIFY(prepareDatabase(dbPath));
        constexpr int kRows = 20000;
        {
            RawConnection raw(dbPath);
            QVERIFY(raw.db.open());
            const int game = insertGame(raw.db, QStringLiteral("Hades"), QStringLiteral("D:/icons/h.png"));
            QVERIFY(raw.db.transaction());
            for (int i = 0; i < kRows; ++i)
                QVERIFY(insertCapture(raw.db, QStringLiteral("D:/Shots/Hades/%1.png").arg(i), game) > 0);
            QVERIFY(exec(raw.db, QStringLiteral(
                "UPDATE captures SET thumbnail_path = 'D:/thumbs/' || id || '.jpg'")));
            QVERIFY(exec(raw.db, QStringLiteral(
                "INSERT INTO folders (path, source) VALUES ('D:/Watched', 'Imported')")));
            QVERIFY(raw.db.commit());
        }
        const quint32 before = changeCounter(dbPath);
        QVERIFY(before > 0);
        {
            CaptureDatabase db(dbPath);
            QElapsedTimer timer;
            timer.start();
            QVERIFY(db.open());
            qInfo() << "opened" << kRows << "captures in" << timer.elapsed() << "ms";
        }
        QCOMPARE(changeCounter(dbPath), before);
    }

    // A listing shows what is stored: a look at the disk would find the moved
    // file here, and would freeze on an offline drive. The next start repairs
    // the row, once.
    void listingsNeverLookAtTheDiskAndTheNextStartRepairs()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("moved.db"));
        QVERIFY(prepareDatabase(dbPath));
        const QString oldRoot = QStringLiteral("Q:/Old/GameHQ");
        const QString newShot = Paths::capturesRoot() + QStringLiteral("/Moved/shot.png");
        const QString newThumb = Paths::thumbnailsDir() + QStringLiteral("/moved.jpg");
        const QString newIcon = Paths::gameIconsDir() + QStringLiteral("/moved.png");
        for (const QString& path : { newShot, newThumb, newIcon })
            QVERIFY(writeFile(path, "x"));
        const QString oldShot = oldRoot + QStringLiteral("/Captures/Moved/shot.png");
        const QString oldThumb = oldRoot + QStringLiteral("/gamehq-data/thumbnails/moved.jpg");
        const QString oldIcon = oldRoot + QStringLiteral("/gamehq-data/game-icons/moved.png");
        const QString oldFolder = oldRoot + QStringLiteral("/Captures/Moved");

        {
            CaptureDatabase db(dbPath);
            QVERIFY(db.open());
            {
                RawConnection raw(dbPath);
                QVERIFY(raw.db.open());
                const int id = insertCapture(raw.db, oldShot,
                                             insertGame(raw.db, QStringLiteral("Moved"), oldIcon));
                QVERIFY(exec(raw.db, QStringLiteral("UPDATE captures SET thumbnail_path = '%1' WHERE id = %2")
                                         .arg(oldThumb).arg(id)));
                QVERIFY(exec(raw.db, QStringLiteral("INSERT INTO folders (path) VALUES ('%1')").arg(oldFolder)));
            }
            const auto captures = db.listCaptures(QStringLiteral("all"));
            QCOMPARE(captures.size(), 1);
            QCOMPARE(captures.first().filePath, oldShot);
            QCOMPARE(captures.first().thumbnailPath, oldThumb);
            QCOMPARE(db.captureIndex().value(oldShot).thumbnailPath, oldThumb);
            QCOMPARE(db.listGames().value(0).iconPath, oldIcon);
            QCOMPARE(db.watchedFolders(), QStringList{ oldFolder });
        }

        CaptureDatabase db(dbPath);
        QVERIFY(db.open());
        const auto captures = db.listCaptures(QStringLiteral("all"));
        QCOMPARE(captures.size(), 1);
        QCOMPARE(captures.first().filePath, newShot);
        QCOMPARE(captures.first().thumbnailPath, newThumb);
        QCOMPARE(db.listGames().value(0).iconPath, newIcon);
        QCOMPARE(db.watchedFolders(), QStringList{ QFileInfo(newShot).path() });
    }

    // The duplicate winner is a pure plan: canonical spelling first, then a
    // present thumbnail, ties to the earlier row. The favorite flag and the
    // best thumbnail are merged from every row of the group, not just the
    // winner's.
    void duplicatePlanChoosesCanonicalWinnerAndMergesState()
    {
        using namespace CaptureRepairPlan;
        const auto row = [](int id, const QString& path, const QString& canonical,
                            const QString& thumbnail, bool favorite, bool thumbnailExists) {
            CaptureRow r;
            r.id = id;
            r.path = path;
            r.canonicalPath = canonical;
            r.thumbnailPath = thumbnail;
            r.favorite = favorite;
            r.thumbnailExists = thumbnailExists;
            return r;
        };

        // A thumbnail does not beat the canonical spelling, but it is kept.
        const auto canonical = planDuplicateMerge({
            row(1, QStringLiteral("Q:/Old/GameHQ/Captures/shot.png"),
                QStringLiteral("D:/GameHQ/Captures/shot.png"),
                QStringLiteral("D:/thumbs/a.jpg"), false, true),
            row(2, QStringLiteral("D:/GameHQ/Captures/shot.png"),
                QStringLiteral("D:/GameHQ/Captures/shot.png"), QString(), true, false),
        });
        QCOMPARE(canonical.winnerIndex, 1);
        QVERIFY(canonical.favorite);
        QCOMPARE(canonical.thumbnailPath, QStringLiteral("D:/thumbs/a.jpg"));

        // Neither row is canonical: the one with the thumbnail wins.
        const auto thumbnail = planDuplicateMerge({
            row(3, QStringLiteral("Q:/Old/a.png"), QStringLiteral("D:/New/a.png"),
                QString(), false, false),
            row(4, QStringLiteral("Q:/Older/a.png"), QStringLiteral("D:/New/a.png"),
                QStringLiteral("D:/thumbs/b.jpg"), true, true),
        });
        QCOMPARE(thumbnail.winnerIndex, 1);
        QVERIFY(thumbnail.favorite);
        QCOMPARE(thumbnail.thumbnailPath, QStringLiteral("D:/thumbs/b.jpg"));

        // Same rank: the earlier row stays the winner.
        const auto tie = planDuplicateMerge({
            row(5, QStringLiteral("D:/New/a.png"), QStringLiteral("D:/New/a.png"),
                QStringLiteral("D:/thumbs/c.jpg"), false, true),
            row(6, QStringLiteral("D:/NEW/A.PNG"), QStringLiteral("D:/New/a.png"),
                QStringLiteral("D:/thumbs/d.jpg"), false, true),
        });
        QCOMPARE(tie.winnerIndex, 0);
        QCOMPARE(tie.thumbnailPath, QStringLiteral("D:/thumbs/c.jpg"));
        QVERIFY(!tie.favorite);

        // Only a lone row already spelling its canonical path is skipped.
        QVERIFY(!duplicateGroupNeedsRepair({ row(7, QStringLiteral("D:/New/a.png"),
                                                 QStringLiteral("D:/New/a.png"), QString(),
                                                 false, false) }));
        QVERIFY(duplicateGroupNeedsRepair({ row(8, QStringLiteral("Q:/Old/a.png"),
                                                QStringLiteral("D:/New/a.png"), QString(),
                                                false, false) }));
    }

    // Path repair planning is pure as well: the brand rewrites cover both old
    // brands and both path separators, the moved-root columns stay the three
    // package-owned ones, and only folders merge on a conflicting path.
    void repairPlanKeepsBrandRewritesAndPathColumns()
    {
        const QStringList brands = CaptureRepairPlan::brandPathRewriteStatements();
        const QString all = brands.join(QLatin1Char('\n'));
        for (const QString& statement : brands)
            QVERIFY(statement.startsWith(QStringLiteral("UPDATE ")));
        QVERIFY(all.contains(QStringLiteral("'/playhq-data/'")));
        QVERIFY(all.contains(QStringLiteral("'/saveplay-data/'")));
        QVERIFY(all.contains(QStringLiteral("thumbnail_path")));
        QVERIFY(all.contains(QStringLiteral("icon_path")));
        QVERIFY(all.contains(QStringLiteral("source IN ('PlayHQ', 'SavePlay')")));

        const QVector<CaptureRepairPlan::PathColumn> columns = CaptureRepairPlan::pathColumns();
        QCOMPARE(columns.size(), 3);
        QCOMPARE(QString::fromLatin1(columns[0].table), QStringLiteral("captures"));
        QCOMPARE(QString::fromLatin1(columns[1].column), QStringLiteral("icon_path"));
        QCOMPARE(QString::fromLatin1(columns[2].table), QStringLiteral("folders"));
        QVERIFY(CaptureRepairPlan::pathColumnMergesOnCollision(columns[2]));
        QVERIFY(!CaptureRepairPlan::pathColumnMergesOnCollision(columns[0]));

        const QString select = CaptureRepairPlan::pathSelectStatement(columns[1]);
        QVERIFY(select.contains(QStringLiteral("SELECT id, icon_path FROM games")));
        QCOMPARE(CaptureRepairPlan::pathUpdateStatement(columns[1]),
                 QStringLiteral("UPDATE games SET icon_path = :path WHERE id = :id"));
        QVERIFY(!CaptureRepairPlan::pathNeedsRewrite(QStringLiteral("D:/a"), QStringLiteral("D:/a")));
        QVERIFY(CaptureRepairPlan::pathNeedsRewrite(QStringLiteral("Q:/a"), QStringLiteral("D:/a")));
    }

    // The same capture registered once before the data root moved and once
    // after collapses to the planned winner: the canonical spelling survives,
    // the other row's favorite is merged, and a second start writes nothing.
    void movedRootsCollapseToTheCanonicalWinnerAndKeepTheFavorite()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("moved-duplicate.db"));
        QVERIFY(prepareDatabase(dbPath));
        const QString oldRoot = QStringLiteral("Q:/Old/GameHQ");
        const QString newShot = Paths::capturesRoot() + QStringLiteral("/Moved/shot.png");
        const QString newThumb = Paths::thumbnailsDir() + QStringLiteral("/moved.jpg");
        QVERIFY(writeFile(newShot, "x"));
        QVERIFY(writeFile(newThumb, "x"));
        const QString oldShot = oldRoot + QStringLiteral("/Captures/Moved/shot.png");
        int staleId = -1;
        int winnerId = -1;
        {
            RawConnection raw(dbPath);
            QVERIFY(raw.db.open());
            staleId = insertCapture(raw.db, oldShot, -1);
            winnerId = insertCapture(raw.db, newShot, -1);
            QVERIFY(staleId > 0 && winnerId > 0);
            QVERIFY(exec(raw.db, QStringLiteral("UPDATE captures SET is_favorite = 1 WHERE id = %1")
                                     .arg(staleId)));
            QVERIFY(exec(raw.db, QStringLiteral("UPDATE captures SET thumbnail_path = '%1' WHERE id = %2")
                                     .arg(newThumb).arg(winnerId)));
        }

        {
            CaptureDatabase db(dbPath);
            QVERIFY(db.open());
            const auto captures = db.listCaptures(QStringLiteral("all"));
            QCOMPARE(captures.size(), 1);
            QCOMPARE(captures.first().filePath, newShot);
            QCOMPARE(captures.first().thumbnailPath, newThumb);
            QVERIFY(captures.first().isFavorite);
        }
        {
            RawConnection check(dbPath);
            QVERIFY(check.db.open());
            QSqlQuery q(QStringLiteral(
                "SELECT id FROM captures WHERE deleted_at IS NULL"), check.db);
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), winnerId);
            QVERIFY(!q.next());
        }

        const quint32 before = changeCounter(dbPath);
        QVERIFY(before > 0);
        {
            CaptureDatabase db(dbPath);
            QVERIFY(db.open());
        }
        QCOMPARE(changeCounter(dbPath), before);
    }

    void theGameListIsReadAgainOnlyAfterAChange()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("list.db"));
        CaptureDatabase db(dbPath);
        QVERIFY(db.open());
        const auto capture = [&](const QString& name) {
            return db.insertCapture(tempDir.filePath(name + QStringLiteral(".png")),
                                    QStringLiteral("screenshot"), name,
                                    QStringLiteral("2026-12-01T12:00:00Z"), QStringLiteral("GameHQ"));
        };
        const int first = capture(QStringLiteral("One"));
        QVERIFY(first > 0);

        const QVector<GameEntry> list = db.listGames();
        QCOMPARE(list.size(), 1);
        // The same shared data, so the rows were not read a second time.
        QCOMPARE(db.listGames().constData(), list.constData());

        QVERIFY(capture(QStringLiteral("Two")) > 0);
        QCOMPARE(db.listGames().size(), 2);
        // A file gone from disk only touches a temporary table.
        QCOMPARE(db.setCapturesMissing({ CaptureDatabase::storedPathKey(
                                           tempDir.filePath(QStringLiteral("Two.png"))) }, true), 1);
        QCOMPARE(db.listGames().size(), 1);
        // The unwatch cleanup deletes through a connection of its own.
        {
            RawConnection other(dbPath);
            QVERIFY(other.db.open());
            QVERIFY(exec(other.db, QStringLiteral("DELETE FROM captures WHERE id = %1").arg(first)));
        }
        LibraryRevision::noteOtherCommit();
        QVERIFY(db.listGames().isEmpty());
    }

    // The capture check asks for the games every 1.5 s on the GUI thread. With
    // the file locked, any access would wait out the 5 s busy timeout.
    void anUnchangedGameListNeverTouchesTheFile()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("locked.db"));
        CaptureDatabase db(dbPath);
        QVERIFY(db.open());
        QVERIFY(db.insertCapture(tempDir.filePath(QStringLiteral("One.png")),
                                 QStringLiteral("screenshot"), QStringLiteral("One"),
                                 QStringLiteral("2026-12-01T12:00:00Z"), QStringLiteral("GameHQ")) > 0);
        const QVector<GameEntry> list = db.listGames();
        QCOMPARE(list.size(), 1);

        RawConnection other(dbPath);
        QVERIFY(other.db.open());
        QVERIFY(exec(other.db, QStringLiteral("BEGIN EXCLUSIVE")));
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 100; ++i)
            QCOMPARE(db.listGames().constData(), list.constData());
        const qint64 took = timer.elapsed();
        QVERIFY(exec(other.db, QStringLiteral("ROLLBACK")));
        QVERIFY2(took < 1000, qPrintable(QString::number(took)));
    }

    void unusedGamesAreRemovedOnceAfterABackup()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("unused.db"));
        QStringList pins;
        const QStringList kept = fillWithUnusedGames(dbPath, tempDir, 5000, &pins);
        QVERIFY(!kept.isEmpty());
        const qint64 sizeBefore = QFileInfo(dbPath).size();

        {
            CaptureDatabase db(dbPath);
            QVERIFY(db.open());
            db.removeUnusedGames(pins);
            QCOMPARE(db.listCaptures(QStringLiteral("all")).size(), 1);
        }
        QVERIFY(QFileInfo(dbPath).size() < sizeBefore / 2);
        {
            RawConnection raw(dbPath);
            QVERIFY(raw.db.open());
            QCOMPARE(gameNames(raw.db), kept);
            QSqlQuery check(QStringLiteral("PRAGMA integrity_check"), raw.db);
            QVERIFY(check.next());
            QCOMPARE(check.value(0).toString(), QStringLiteral("ok"));
        }
        // The backup still has everything.
        {
            RawConnection backup(GameRowRepair::backupPath(dbPath));
            QVERIFY(backup.db.open());
            QCOMPARE(gameCount(backup.db), 5000 + 1 + int(kept.size()));
        }

        // Once: a row without captures that appears later is left alone.
        {
            RawConnection raw(dbPath);
            QVERIFY(raw.db.open());
            QVERIFY(insertGame(raw.db, QStringLiteral("Later"), QString()) > 0);
        }
        {
            CaptureDatabase db(dbPath);
            QVERIFY(db.open());
            db.removeUnusedGames(pins);
        }
        RawConnection raw(dbPath);
        QVERIFY(raw.db.open());
        QCOMPARE(gameCount(raw.db), int(kept.size()) + 1);
    }

    void aFailedUnusedGameCleanupChangesNothingAndIsRetried()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("failed.db"));
        QStringList pins;
        const QStringList kept = fillWithUnusedGames(dbPath, tempDir, 20, &pins);
        QVERIFY(!kept.isEmpty());
        const int before = 20 + 1 + int(kept.size());
        const auto cleanUp = [&] {
            CaptureDatabase db(dbPath);
            if (!db.open())
                return -1;
            db.removeUnusedGames(pins);
            RawConnection raw(dbPath);
            return raw.db.open() ? gameCount(raw.db) : -1;
        };

        // No backup, no cleanup: a folder already has the backup's name.
        const QString backup = GameRowRepair::backupPath(dbPath);
        QVERIFY(QDir().mkpath(backup + QStringLiteral("/occupied")));
        QCOMPARE(cleanUp(), before);
        QVERIFY(QDir(backup).removeRecursively());

        // A row that cannot go takes the whole removal back.
        const auto rawExec = [&](const QString& sql) {
            RawConnection raw(dbPath);
            return raw.db.open() && exec(raw.db, sql);
        };
        QVERIFY(rawExec(QStringLiteral(
            "CREATE TRIGGER fail_unused BEFORE DELETE ON games WHEN OLD.display_name = 'Page 15 - Brave' "
            "BEGIN SELECT RAISE(ABORT, 'injected cleanup failure'); END")));
        QCOMPARE(cleanUp(), before);
        QVERIFY(rawExec(QStringLiteral("DROP TRIGGER fail_unused")));

        QCOMPARE(cleanUp(), int(kept.size()));

        // Stopped between the removal and the compaction: only that is redone.
        QVERIFY(rawExec(QStringLiteral("UPDATE settings SET value = 'removed' "
                                       "WHERE key = 'internal.unused_games_cleanup'")));
        QCOMPARE(cleanUp(), int(kept.size()));
        RawConnection raw(dbPath);
        QVERIFY(raw.db.open());
        QCOMPARE(settingValue(raw.db, QStringLiteral("internal.unused_games_cleanup")),
                 QStringLiteral("done"));
    }

    // 0.8.3 beta 2 left its screenshots to the folder watcher, which lists
    // every file as Imported. Only GameHQ's own log line for that very file
    // changes a row back.
    void onlyScreenshotsGameHqLoggedStopBeingImported()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString dbPath = tempDir.filePath(QStringLiteral("origin.db"));
        QVERIFY(prepareDatabase(dbPath));

        const QDateTime now = QDateTime::currentDateTime();
        QByteArray log;
        const auto addShot = [&](const QString& name, qint64 loggedBytes, const QDateTime& logged) {
            const QString path = tempDir.filePath(name);
            if (!writeFile(path, "12345678"))
                return -1;
            if (loggedBytes > 0) {
                QString line;
                // Exactly what ScreenshotService streams.
                QDebug(&line) << "Screenshot: saved" << path << "(" << 2560 << "x" << 1440 << ")"
                              << QStringLiteral("JPEG q90") << loggedBytes << "bytes"
                              << "encode+write" << 12 << "ms";
                log += logged.toString(Qt::ISODateWithMs).toLatin1() + " INF " + line.toUtf8() + "\r\n";
            }
            RawConnection raw(dbPath);
            if (!raw.db.open())
                return -1;
            const int id = insertCapture(raw.db, path, -1);
            return exec(raw.db, QStringLiteral("UPDATE captures SET source = 'Imported', game_id = NULL "
                                               "WHERE id = %1").arg(id)) ? id : -1;
        };
        const int ours = addShot(QString::fromUtf8("Gra \xc5\xbb/2026-12-20_12-00-00.jpg"), 8, now);
        const int unlogged = addShot(QStringLiteral("Game/unlogged.jpg"), 0, now);
        const int replaced = addShot(QStringLiteral("Game/replaced.jpg"), 9, now);
        const int rewritten = addShot(QStringLiteral("Game/rewritten.jpg"), 8, now.addSecs(-3600));
        QVERIFY(ours > 0 && unlogged > 0 && replaced > 0 && rewritten > 0);
        const QString logPath = Paths::logsDir() + QStringLiteral("/gamehq.1.log");
        QVERIFY(writeFile(logPath, log));
        const auto removeLog = qScopeGuard([&] { QFile::remove(logPath); });
        {
            RawConnection raw(dbPath);
            QVERIFY(raw.db.open());
            QVERIFY(clearSetting(raw.db, QStringLiteral("internal.screenshot_origin_done")));
        }

        QVERIFY(prepareDatabase(dbPath));

        RawConnection raw(dbPath);
        QVERIFY(raw.db.open());
        QCOMPARE(sourceOf(raw.db, ours), QStringLiteral("GameHQ"));
        QCOMPARE(sourceOf(raw.db, unlogged), QStringLiteral("Imported"));
        QCOMPARE(sourceOf(raw.db, replaced), QStringLiteral("Imported"));
        QCOMPARE(sourceOf(raw.db, rewritten), QStringLiteral("Imported"));
    }
};

// QTEST_MAIN, not QTEST_GUILESS_MAIN: the repair pass reaches
// GameIconCache::iconPathForExecutable, whose QFileIconProvider fallback is a
// QtWidgets class that segfaults under a bare QCoreApplication.
QTEST_MAIN(TestCaptureDatabaseRepair)
#include "tst_capturedatabaserepair.moc"
