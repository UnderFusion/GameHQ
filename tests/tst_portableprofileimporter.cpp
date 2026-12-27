#include <QtTest>

#include "config/PortableProfileImporter.h"
#include "storage/CaptureDatabase.h"
#include "support/FixtureFile.h"

#include <QAtomicInt>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>

namespace
{
using TestFixture::writeFile;

QByteArray readFile(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QByteArray treeDigest(const QString& root)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QDir base(root);
    const QFileInfoList files = base.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot,
                                                   QDir::Name);
    std::function<void(const QString&)> visit = [&](const QString& directory) {
        QDir current(directory);
        for (const QFileInfo& entry : current.entryInfoList(
                 QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            const QByteArray relative = QDir::fromNativeSeparators(base.relativeFilePath(entry.absoluteFilePath())).toUtf8();
            hash.addData(relative);
            if (entry.isDir())
                visit(entry.absoluteFilePath());
            else
                hash.addData(readFile(entry.absoluteFilePath()));
        }
    };
    Q_UNUSED(files);
    visit(root);
    return hash.result();
}

bool createDatabase(const QString& path, int schemaVersion = 3)
{
    const QString connection = QStringLiteral("fixture-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    bool ok = false;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(path);
        if (db.open()) {
            QSqlQuery q(db);
            ok = q.exec(QStringLiteral("CREATE TABLE games (id INTEGER PRIMARY KEY, executable_path TEXT, icon_path TEXT)"))
                && q.exec(QStringLiteral("CREATE TABLE captures (id INTEGER PRIMARY KEY, file_path TEXT UNIQUE, thumbnail_path TEXT, game_id INTEGER REFERENCES games(id))"))
                && q.exec(QStringLiteral("CREATE TABLE folders (id INTEGER PRIMARY KEY, path TEXT UNIQUE)"))
                && q.exec(QStringLiteral("CREATE TABLE sound_settings (id INTEGER PRIMARY KEY, sound_file TEXT)"))
                && q.exec(QStringLiteral("CREATE TABLE settings (key TEXT PRIMARY KEY, value TEXT)"))
                && q.exec(QStringLiteral("CREATE TABLE binding_overrides (id INTEGER PRIMARY KEY)"))
                && q.exec(QStringLiteral("PRAGMA user_version = %1").arg(schemaVersion));
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connection);
    return ok;
}

bool execDatabase(const QString& path, const QStringList& statements)
{
    const QString connection = QStringLiteral("fixture-write-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    bool ok = true;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(path);
        ok = db.open();
        for (const QString& statement : statements) {
            QSqlQuery q(db);
            ok = ok && q.exec(statement);
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(connection);
    return ok;
}

QVariant scalar(const QString& path, const QString& sql)
{
    const QString connection = QStringLiteral("fixture-read-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    QVariant value;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(path);
        if (db.open()) {
            QSqlQuery q(db);
            if (q.exec(sql) && q.next())
                value = q.value(0);
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connection);
    return value;
}

// Creates a WAL-mode source whose newly committed row exists only in
// gamehq.db-wal, matching a raw copy of a profile that was never checkpointed.
bool createWalOnlyCommittedRow(const QString& databasePath)
{
    const QString scratch = QDir(QFileInfo(databasePath).absolutePath())
        .filePath(QStringLiteral("wal-fixture-%1").arg(QUuid::createUuid().toString(QUuid::Id128)));
    const QString scratchDb = scratch + QStringLiteral("/gamehq.db");
    const QString scratchWal = scratchDb + QStringLiteral("-wal");
    if (!QDir().mkpath(scratch) || !QFile::copy(databasePath, scratchDb))
        return false;
    bool ok = false;
    const QString connection = QStringLiteral("wal-fixture-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(scratchDb);
        ok = db.open();
        if (ok) {
            {
                QSqlQuery query(db);
                ok = query.exec(QStringLiteral("PRAGMA journal_mode=WAL")) && query.next()
                    && query.value(0).toString().compare(QStringLiteral("wal"), Qt::CaseInsensitive) == 0;
                if (ok)
                    ok = query.exec(QStringLiteral("PRAGMA wal_autocheckpoint=0"));
                if (ok)
                    ok = query.exec(QStringLiteral(
                        "INSERT INTO captures VALUES (42, 'portable:/Captures/Game A/wal-only.png', NULL, NULL)"));
            }
            ok = ok && QFileInfo(scratchWal).size() > 0
                && QFile::remove(databasePath)
                && !QFileInfo::exists(databasePath + QStringLiteral("-wal"))
                && QFile::copy(scratchDb, databasePath)
                && QFile::copy(scratchWal, databasePath + QStringLiteral("-wal"));
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connection);
    QDir(scratch).removeRecursively();
    return ok;
}

struct Fixture {
    QTemporaryDir root;
    QString source;
    QString destination;

    Fixture()
    {
        source = root.filePath(QStringLiteral("Portable Łódź"));
        destination = root.filePath(QStringLiteral("Installed profile"));
        QDir().mkpath(source + QStringLiteral("/gamehq-data/sound-packs/custom"));
        writeFile(source + QStringLiteral("/portable.flag"), "portable");
        writeFile(source + QStringLiteral("/GameHQ.exe"), "fixture");
        writeFile(source + QStringLiteral("/Captures/Game A/shot.png"), "capture-bytes");
        writeFile(source + QStringLiteral("/gamehq-data/sound-packs/custom/notify.wav"), "sound-bytes");
        createDatabase(source + QStringLiteral("/gamehq-data/gamehq.db"));
    }

    PortableProfileImporter::Options options(
        PortableProfileImporter::FailurePoint failure = PortableProfileImporter::FailurePoint::None) const
    {
        return { source, destination, failure };
    }
};

QString journalPathFor(const QString& destinationRoot)
{
    const QFileInfo destination(destinationRoot);
    return QDir(destination.absolutePath())
        .filePath(QStringLiteral(".%1.import-transaction.json").arg(destination.fileName()));
}

QJsonObject readJournal(const QString& destinationRoot)
{
    return QJsonDocument::fromJson(readFile(journalPathFor(destinationRoot))).object();
}

bool writeJournal(const QString& destinationRoot, const QJsonObject& journal)
{
    return writeFile(journalPathFor(destinationRoot), QJsonDocument(journal).toJson());
}

bool hasImportLeftovers(const QString& destinationRoot)
{
    const QFileInfo destination(destinationRoot);
    const QString prefix = QStringLiteral(".%1.import-").arg(destination.fileName());
    const QFileInfoList entries = QDir(destination.absolutePath())
        .entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries);
    for (const QFileInfo& entry : entries) {
        if (entry.fileName().startsWith(prefix))
            return true;
    }
    return false;
}
}

class TestPortableProfileImporter : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void importsAndRewritesAuditedState()
    {
        Fixture fixture;
        const QString db = fixture.source + QStringLiteral("/gamehq-data/gamehq.db");
        const QString external = QDir::cleanPath(fixture.root.filePath(QStringLiteral("External/Game.exe")));
        QVERIFY(execDatabase(db, {
            QStringLiteral("INSERT INTO games VALUES (1, '%1', 'portable:/gamehq-data/game-icons/a.png')").arg(external),
            QStringLiteral("INSERT INTO captures VALUES (1, 'portable:/Captures/Game A/shot.png', 'portable:/gamehq-data/thumbnails/a.jpg', 1)"),
            QStringLiteral("INSERT INTO captures VALUES (2, 'portable:/Captures/Game A/missing.png', 'portable:/gamehq-data/thumbnails/missing.jpg', 1)"),
            QStringLiteral("INSERT INTO folders VALUES (1, 'portable:/Captures')"),
            QStringLiteral("INSERT INTO folders VALUES (2, 'portable:/captures')"),
            QStringLiteral("INSERT INTO sound_settings VALUES (1, 'portable:/gamehq-data/sound-packs/custom/notify.wav')"),
            QStringLiteral("INSERT INTO settings VALUES ('internal.icon_format', 'old')")
        }));
        const QJsonObject config {
            { QStringLiteral("storage.screenshots_root"), QStringLiteral("portable:/Captures") },
            { QStringLiteral("storage.clips_root"), QString() },
            { QStringLiteral("internal.capture_root_history"), QJsonArray {
                QStringLiteral("portable:/Captures"), QStringLiteral("portable:/captures") } },
            { QStringLiteral("theme.active_skin"), QStringLiteral("obsidian") }
        };
        QVERIFY(writeFile(fixture.source + QStringLiteral("/gamehq-data/config.json"),
                          QJsonDocument(config).toJson()));
        const QByteArray sourceBefore = treeDigest(fixture.source);

        PortableProfileImporter::Result result;
        QString error;
        QVERIFY2(PortableProfileImporter::importProfile(fixture.options(), result, error), qPrintable(error));
        QCOMPARE(treeDigest(fixture.source), sourceBefore);
        QCOMPARE(result.captures, 2);
        QCOMPARE(result.games, 1);
        QCOMPARE(result.watchedFolders, 1);
        QCOMPARE(result.copiedSounds, 1);

        const QString importedDb = fixture.destination + QStringLiteral("/gamehq.db");
        QCOMPARE(scalar(importedDb, QStringLiteral("SELECT file_path FROM captures WHERE id = 1")).toString(),
                 QDir::cleanPath(fixture.source + QStringLiteral("/Captures/Game A/shot.png")));
        QVERIFY(scalar(importedDb, QStringLiteral("SELECT thumbnail_path FROM captures")).isNull());
        QCOMPARE(scalar(importedDb, QStringLiteral("SELECT executable_path FROM games")).toString(), external);
        QVERIFY(scalar(importedDb, QStringLiteral("SELECT icon_path FROM games")).isNull());
        QCOMPARE(scalar(importedDb, QStringLiteral("SELECT COUNT(*) FROM settings WHERE key='internal.icon_format'")).toInt(), 0);
        QCOMPARE(scalar(importedDb, QStringLiteral("SELECT COUNT(*) FROM folders")).toInt(), 1);
        QCOMPARE(readFile(fixture.destination + QStringLiteral("/sound-packs/custom/notify.wav")), QByteArray("sound-bytes"));
        QVERIFY(QFileInfo(result.evidencePath).isFile());

        const QJsonObject importedConfig = QJsonDocument::fromJson(
            readFile(fixture.destination + QStringLiteral("/config.json"))).object();
        QCOMPARE(importedConfig.value(QStringLiteral("storage.screenshots_root")).toString(),
                 QDir::cleanPath(fixture.source + QStringLiteral("/Captures")));
        QCOMPARE(importedConfig.value(QStringLiteral("internal.capture_root_history")).toArray().size(), 1);
    }

    // The database the running version writes, not a hand-made table set: the
    // importer once stopped at schema 3 while the app had moved on, and refused
    // every profile a current GameHQ had opened.
    void importsAProfileWrittenByTheCurrentVersion()
    {
        Fixture fixture;
        const QString source = fixture.source + QStringLiteral("/gamehq-data/gamehq.db");
        const QString external = QDir::cleanPath(fixture.root.filePath(QStringLiteral("External/Game.exe")));
        QVERIFY(QFile::remove(source));
        QString presetId;
        {
            CaptureDatabase database(source);
            QVERIFY(database.open());
            QCOMPARE(database.schemaVersion(), CaptureDatabase::kCurrentSchemaVersion);
            const MappingPresetRow row{QStringLiteral("global.screenshot"), 1,
                                       QStringLiteral("gamepad.south"), QStringLiteral("tap"), 0, false, 2};
            presetId = database.createMappingPreset(QStringLiteral("controller"),
                                                    QStringLiteral("Racing"), {row});
            QVERIFY(!presetId.isEmpty());
            QVERIFY(database.setMappingAssignment(QStringLiteral("controller"), QStringLiteral("game"),
                                                  external, presetId));
        }
        QVERIFY(execDatabase(source, {
            QStringLiteral("INSERT INTO games (id, display_name, process_name, executable_path, icon_path, created_at) "
                           "VALUES (1, 'Game A', 'game.exe', '%1', 'portable:/gamehq-data/game-icons/a.png', "
                           "'2026-01-01T00:00:00Z')").arg(external),
            QStringLiteral("INSERT INTO captures (id, file_path, type, game_id, created_at, is_favorite, thumbnail_path) "
                           "VALUES (1, 'portable:/Captures/Game A/shot.png', 'screenshot', 1, "
                           "'2026-01-01T00:00:00Z', 1, 'portable:/gamehq-data/thumbnails/a.jpg')"),
            QStringLiteral("INSERT INTO folders (path) VALUES ('portable:/Captures')"),
            QStringLiteral("INSERT INTO controller_layouts (logical_id, layout_signature) VALUES ('controller-a1', 'sig')")
        }));
        QVERIFY(writeFile(fixture.source + QStringLiteral("/gamehq-data/config.json"),
                          R"({"theme.active_skin":"obsidian","storage.clips_root":"portable:/Captures"})"));
        // The installed profile was opened once by the same version.
        QVERIFY(QDir().mkpath(fixture.destination));
        {
            CaptureDatabase database(fixture.destination + QStringLiteral("/gamehq.db"));
            QVERIFY(database.open());
        }

        const QByteArray sourceBefore = treeDigest(fixture.source);
        PortableProfileImporter::Result result;
        QString error;
        QVERIFY2(PortableProfileImporter::importProfile(fixture.options(), result, error), qPrintable(error));
        QCOMPARE(treeDigest(fixture.source), sourceBefore);
        QCOMPARE(result.captures, 1);

        const QString captures = QDir::cleanPath(fixture.source + QStringLiteral("/Captures"));
        const QJsonObject config = QJsonDocument::fromJson(
            readFile(fixture.destination + QStringLiteral("/config.json"))).object();
        QCOMPARE(config.value(QStringLiteral("theme.active_skin")).toString(), QStringLiteral("obsidian"));
        QCOMPARE(config.value(QStringLiteral("storage.clips_root")).toString(), captures);

        CaptureDatabase imported(fixture.destination + QStringLiteral("/gamehq.db"));
        QVERIFY(imported.open());
        const QVector<CaptureRecord> rows = imported.listCaptures(QStringLiteral("all"));
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().filePath, captures + QStringLiteral("/Game A/shot.png"));
        QVERIFY(rows.first().isFavorite);
        const MappingAssignment assignment = imported.mappingAssignment(
            QStringLiteral("controller"), QStringLiteral("game"), external);
        QCOMPARE(assignment.presetId, presetId);
        const QVector<MappingPresetRow> preset = imported.mappingPresetRows(presetId);
        QCOMPARE(preset.size(), 1);
        QCOMPARE(preset.first().triggerCode, QStringLiteral("gamepad.south"));
        QCOMPARE(preset.first().tapCount, 2);
        QCOMPARE(imported.controllerLayout(QStringLiteral("controller-a1")).layoutSignature,
                 QStringLiteral("sig"));

        // No column of the current schema may keep a path only the portable
        // copy can resolve; a table added later has to be covered here too.
        const QString importedPath = fixture.destination + QStringLiteral("/gamehq.db");
        const QString columns = QStringLiteral(
            "FROM sqlite_master m JOIN pragma_table_info(m.name) c "
            "WHERE m.type = 'table' AND m.name NOT LIKE 'sqlite_%' ORDER BY m.name, c.cid");
        const int count = scalar(importedPath, QStringLiteral("SELECT COUNT(*) ") + columns).toInt();
        QVERIFY(count > 0);
        for (int i = 0; i < count; ++i) {
            const QString name = scalar(importedPath, QStringLiteral(
                "SELECT '\"' || m.name || '\" WHERE \"' || c.name || '\"' %1 LIMIT 1 OFFSET %2")
                .arg(columns).arg(i)).toString();
            QVERIFY(!name.isEmpty());
            const QVariant left = scalar(importedPath, QStringLiteral(
                "SELECT COUNT(*) FROM %1 LIKE 'portable:%'").arg(name));
            QVERIFY2(left.isValid() && left.toInt() == 0, qPrintable(name));
        }
    }

    void rejectsUnknownPortablePathsAndEscapes()
    {
        for (const QJsonObject& config : {
                 QJsonObject{{ QStringLiteral("future.path"), QStringLiteral("portable:/Captures") }},
                 QJsonObject{{ QStringLiteral("future.path"), QStringLiteral("PORTABLE:/Captures") }},
                 QJsonObject{{ QStringLiteral("storage.screenshots_root"), QStringLiteral("portable:/../outside") }} }) {
            Fixture fixture;
            QVERIFY(writeFile(fixture.source + QStringLiteral("/gamehq-data/config.json"),
                              QJsonDocument(config).toJson()));
            const QByteArray before = treeDigest(fixture.source);
            PortableProfileImporter::Result result;
            QString error;
            QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
            QVERIFY(error.contains(QStringLiteral("portable"), Qt::CaseInsensitive)
                    || error.contains(QStringLiteral("escape"), Qt::CaseInsensitive));
            QCOMPARE(treeDigest(fixture.source), before);
            QVERIFY(!QFileInfo::exists(fixture.destination));
        }
    }

    void rejectsPopulatedDestinationAndNewerSchema()
    {
        {
            Fixture fixture;
            QVERIFY(writeFile(fixture.destination + QStringLiteral("/unrelated.txt"), "keep"));
            PortableProfileImporter::Result result;
            QString error;
            QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
            QCOMPARE(readFile(fixture.destination + QStringLiteral("/unrelated.txt")), QByteArray("keep"));
        }
        {
            Fixture fixture;
            QVERIFY(writeFile(fixture.destination + QStringLiteral("/config.json"),
                              R"({"ui.window_width":1280,"internal.updates.etag":"test"})"));
            QVERIFY(createDatabase(fixture.destination + QStringLiteral("/gamehq.db")));
            QVERIFY(execDatabase(fixture.destination + QStringLiteral("/gamehq.db"),
                                 { QStringLiteral("INSERT INTO settings VALUES ('internal.repairs_v1_done', '1')") }));
            PortableProfileImporter::Result result;
            QString error;
            QVERIFY2(PortableProfileImporter::importProfile(fixture.options(), result, error), qPrintable(error));
        }
        {
            Fixture fixture;
            QVERIFY(writeFile(fixture.destination + QStringLiteral("/config.json"),
                              R"({"theme.active_skin":"light"})"));
            PortableProfileImporter::Result result;
            QString error;
            QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
            QVERIFY(error.contains(QStringLiteral("non-default")));
        }
        {
            Fixture fixture;
            QVERIFY(execDatabase(fixture.source + QStringLiteral("/gamehq-data/gamehq.db"),
                                 { QStringLiteral("PRAGMA user_version = %1")
                                       .arg(CaptureDatabase::kCurrentSchemaVersion + 1) }));
            PortableProfileImporter::Result result;
            QString error;
            QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
            QVERIFY(error.contains(QStringLiteral("schema")));
        }
    }

    // The destination was called empty from a fixed list of tables and files.
    // Anything it did not name - a sound the user added, a table a newer schema
    // introduced - read as empty and was then overwritten by the import.
    void refusesADestinationHoldingUserDataOutsideTheKnownList()
    {
        {
            // sound-packs was allowed as a directory without ever being opened,
            // and the import writes into that very folder.
            Fixture fixture;
            QVERIFY(writeFile(fixture.destination + QStringLiteral("/sound-packs/mine/alert.wav"),
                              "user-sound"));
            PortableProfileImporter::Result result;
            QString error;
            QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
            QVERIFY2(error.contains(QStringLiteral("sound-packs")), qPrintable(error));
            QCOMPARE(readFile(fixture.destination + QStringLiteral("/sound-packs/mine/alert.wav")),
                     QByteArray("user-sound"));
        }
        {
            // A table the fixed list never mentioned. It must fail closed.
            Fixture fixture;
            QVERIFY(QDir().mkpath(fixture.destination));
            QVERIFY(createDatabase(fixture.destination + QStringLiteral("/gamehq.db")));
            QVERIFY(execDatabase(fixture.destination + QStringLiteral("/gamehq.db"), {
                QStringLiteral("CREATE TABLE playlists (id INTEGER PRIMARY KEY, name TEXT)"),
                QStringLiteral("INSERT INTO playlists VALUES (1, 'Best of 2026')") }));
            PortableProfileImporter::Result result;
            QString error;
            QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
            QCOMPARE(scalar(fixture.destination + QStringLiteral("/gamehq.db"),
                            QStringLiteral("SELECT name FROM playlists")).toString(),
                     QStringLiteral("Best of 2026"));
        }
        {
            // A settings key that is not one of the internal startup sentinels.
            Fixture fixture;
            QVERIFY(QDir().mkpath(fixture.destination));
            QVERIFY(createDatabase(fixture.destination + QStringLiteral("/gamehq.db")));
            QVERIFY(execDatabase(fixture.destination + QStringLiteral("/gamehq.db"),
                                 { QStringLiteral("INSERT INTO settings VALUES ('user.note', 'keep me')") }));
            PortableProfileImporter::Result result;
            QString error;
            QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
            QCOMPARE(scalar(fixture.destination + QStringLiteral("/gamehq.db"),
                            QStringLiteral("SELECT value FROM settings WHERE key='user.note'")).toString(),
                     QStringLiteral("keep me"));
        }
    }

    // The flip side: a destination that only looks used because GameHQ was
    // started once must still import, or the feature is unusable.
    void acceptsADestinationAFirstLaunchLeftBehind()
    {
        Fixture fixture;
        QVERIFY(QDir().mkpath(fixture.destination + QStringLiteral("/sound-packs")));
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/logs/gamehq.log"), "log line"));
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/thumbnails/a.jpg"), "thumb"));
        QVERIFY(createDatabase(fixture.destination + QStringLiteral("/gamehq.db")));
        QVERIFY(execDatabase(fixture.destination + QStringLiteral("/gamehq.db"), {
            QStringLiteral("CREATE TABLE bindings (id INTEGER PRIMARY KEY, action TEXT)"),
            QStringLiteral("INSERT INTO bindings VALUES (1, 'screenshot')"),
            QStringLiteral("INSERT INTO settings VALUES ('internal.repairs_v1_done', '1')") }));
        PortableProfileImporter::Result result;
        QString error;
        QVERIFY2(PortableProfileImporter::importProfile(fixture.options(), result, error),
                 qPrintable(error));
    }

    static QByteArray trustState(int sequence)
    {
        return QByteArray("{\"schemaVersion\":1,\"highestReleaseSequence\":")
            + QByteArray::number(sequence) + QByteArray(",\"manifestSha256\":\"")
            + QByteArray(64, 'a') + QByteArray("\"}");
    }

    static int trustSequence(const QString& path)
    {
        const QByteArray text = readFile(path);
        const int start = text.indexOf("\"highestReleaseSequence\":") + 25;
        return text.mid(start, text.indexOf(',', start) - start).toInt();
    }

    // What an installed GameHQ writes on its own before the user ever reaches
    // Import: release notes cache, an empty share/, the crash marker, a
    // quarantined config and the anti-rollback state. None of it is library
    // data, so the import proceeds; the trust state and the quarantined
    // config are kept, the per-run files are not.
    void acceptsAnInstalledProfileWithAppGeneratedState()
    {
        Fixture fixture;
        const QString dest = fixture.destination;
        QVERIFY(writeFile(dest + QStringLiteral("/release-notes-cache/discovery.json"), "{\"x\":1}"));
        QVERIFY(writeFile(dest + QStringLiteral("/share/discord-webhooks.json"), "{}"));
        QVERIFY(writeFile(dest + QStringLiteral("/session.marker"), "pid"));
        QVERIFY(writeFile(dest + QStringLiteral("/config.json.corrupt-20261020-101010.json"), "{broken"));
        QVERIFY(writeFile(dest + QStringLiteral("/release-trust-state.json"), trustState(7)));
        PortableProfileImporter::Result result;
        QString error;
        QVERIFY2(PortableProfileImporter::importProfile(fixture.options(), result, error),
                 qPrintable(error));
        QCOMPARE(trustSequence(dest + QStringLiteral("/release-trust-state.json")), 7);
        QCOMPARE(readFile(dest + QStringLiteral("/config.json.corrupt-20261020-101010.json")),
                 QByteArray("{broken"));
        QVERIFY(!QFileInfo::exists(dest + QStringLiteral("/session.marker")));
    }

    // Import must never lower update protection: the stricter (higher)
    // release sequence of the two profiles wins.
    void keepsTheStricterReleaseTrustState()
    {
        for (const auto& [installed, portable] : { std::pair{ 3, 9 }, std::pair{ 9, 3 } }) {
            Fixture fixture;
            QVERIFY(writeFile(fixture.destination + QStringLiteral("/release-trust-state.json"),
                              trustState(installed)));
            QVERIFY(writeFile(fixture.source + QStringLiteral("/gamehq-data/release-trust-state.json"),
                              trustState(portable)));
            PortableProfileImporter::Result result;
            QString error;
            QVERIFY2(PortableProfileImporter::importProfile(fixture.options(), result, error),
                     qPrintable(error));
            QCOMPARE(trustSequence(fixture.destination + QStringLiteral("/release-trust-state.json")), 9);
        }
        {
            // Unreadable protection state is never silently replaced.
            Fixture fixture;
            QVERIFY(writeFile(fixture.destination + QStringLiteral("/release-trust-state.json"), "garbage"));
            PortableProfileImporter::Result result;
            QString error;
            QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
            QCOMPARE(readFile(fixture.destination + QStringLiteral("/release-trust-state.json")),
                     QByteArray("garbage"));
        }
    }

    void refusesAShareFolderHoldingUserData()
    {
        Fixture fixture;
        const QByteArray hooks = "{\"hooks\":[{\"name\":\"clips\"}]}";
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/share/discord-webhooks.json"), hooks));
        PortableProfileImporter::Result result;
        QString error;
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
        QVERIFY2(error.contains(QStringLiteral("share")), qPrintable(error));
        QCOMPARE(readFile(fixture.destination + QStringLiteral("/share/discord-webhooks.json")), hooks);
    }

    void rejectsPortableGameExecutableAndDatabaseSetting()
    {
        for (const QString& statement : {
                 QStringLiteral("INSERT INTO games VALUES (1, 'portable:/Game.exe', NULL)"),
                 QStringLiteral("INSERT INTO settings VALUES ('future.path', 'portable:/secret')") }) {
            Fixture fixture;
            QVERIFY(execDatabase(fixture.source + QStringLiteral("/gamehq-data/gamehq.db"), {statement}));
            PortableProfileImporter::Result result;
            QString error;
            QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
            QVERIFY(error.contains(QStringLiteral("portable"), Qt::CaseInsensitive));
            QVERIFY(!QFileInfo::exists(fixture.destination));
        }
    }

    void rejectsMissingReferencedSound()
    {
        Fixture fixture;
        QVERIFY(execDatabase(fixture.source + QStringLiteral("/gamehq-data/gamehq.db"), {
            QStringLiteral("INSERT INTO sound_settings VALUES (1, 'portable:/gamehq-data/sound-packs/missing.wav')")
        }));
        PortableProfileImporter::Result result;
        QString error;
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
        QVERIFY(error.contains(QStringLiteral("missing")));
        QVERIFY(!QFileInfo::exists(fixture.destination));
    }

    void rollsBackEveryInjectedFailure_data()
    {
        QTest::addColumn<int>("failure");
        using F = PortableProfileImporter::FailurePoint;
        QTest::newRow("after staging") << int(F::AfterStaging);
        QTest::newRow("after database") << int(F::AfterDatabaseRewrite);
        QTest::newRow("before publish") << int(F::BeforePublish);
        QTest::newRow("after backup") << int(F::AfterDestinationBackup);
        QTest::newRow("after publish") << int(F::AfterPublish);
    }

    void rollsBackEveryInjectedFailure()
    {
        QFETCH(int, failure);
        Fixture fixture;
        QVERIFY(QDir().mkpath(fixture.destination));
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/config.json"), "{}"));
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/logs/startup.log"), "preserve-empty-profile"));
        const QByteArray sourceBefore = treeDigest(fixture.source);
        const QByteArray destinationBefore = treeDigest(fixture.destination);

        PortableProfileImporter::Result result;
        QString error;
        QVERIFY(!PortableProfileImporter::importProfile(
            fixture.options(static_cast<PortableProfileImporter::FailurePoint>(failure)), result, error));
        QVERIFY(error.contains(QStringLiteral("Injected")));
        QCOMPARE(treeDigest(fixture.source), sourceBefore);
        QCOMPARE(treeDigest(fixture.destination), destinationBefore);

        error.clear();
        QVERIFY2(PortableProfileImporter::importProfile(fixture.options(), result, error), qPrintable(error));
        QVERIFY(QFileInfo(fixture.destination + QStringLiteral("/gamehq.db")).isFile());
    }

    void firstInstallRollbackAfterPublishNeedsNoBackup()
    {
        Fixture fixture;
        const auto source = treeDigest(fixture.source);
        PortableProfileImporter::Result result;
        QString error;
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(
            PortableProfileImporter::FailurePoint::AfterPublish), result, error));
        QCOMPARE(error, QStringLiteral("Injected portable-import failure."));
        QVERIFY(!QFileInfo::exists(fixture.destination));
        QVERIFY(!hasImportLeftovers(fixture.destination));
        QCOMPARE(treeDigest(fixture.source), source);
        QVERIFY2(PortableProfileImporter::importProfile(fixture.options(), result, error), qPrintable(error));
    }

    void recoversHardInterruptions_data()
    {
        QTest::addColumn<int>("failure");
        using F = PortableProfileImporter::FailurePoint;
        QTest::newRow("before destination backup") << int(F::InterruptBeforeDestinationBackup);
        QTest::newRow("destination backed up") << int(F::InterruptAfterDestinationBackup);
        QTest::newRow("staged profile published") << int(F::InterruptAfterPublish);
    }

    void recoversHardInterruptions()
    {
        QFETCH(int, failure);
        Fixture fixture;
        QVERIFY(QDir().mkpath(fixture.destination));
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/config.json"), "{}"));
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/logs/startup.log"), "original"));
        const QByteArray sourceBefore = treeDigest(fixture.source);
        const QByteArray destinationBefore = treeDigest(fixture.destination);

        PortableProfileImporter::Result result;
        QString error;
        QVERIFY(!PortableProfileImporter::importProfile(
            fixture.options(static_cast<PortableProfileImporter::FailurePoint>(failure)), result, error));
        QVERIFY(error.contains(QStringLiteral("hard interruption")));
        QCOMPARE(treeDigest(fixture.source), sourceBefore);

        error.clear();
        QVERIFY2(PortableProfileImporter::importProfile(fixture.options(), result, error), qPrintable(error));
        QCOMPARE(treeDigest(fixture.source), sourceBefore);
        QVERIFY(treeDigest(fixture.destination) != destinationBefore);
        QVERIFY(QFileInfo(fixture.destination + QStringLiteral("/gamehq.db")).isFile());
        const QString parent = QFileInfo(fixture.destination).absolutePath();
        const QString prefix = QStringLiteral(".%1.import-").arg(QFileInfo(fixture.destination).fileName());
        for (const QFileInfo& entry : QDir(parent).entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries))
            QVERIFY2(!entry.fileName().startsWith(prefix), qPrintable(entry.fileName()));
    }

    void recoveryPreservesARecreatedProfile()
    {
        Fixture fixture;
        QVERIFY(QDir().mkpath(fixture.destination));
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/config.json"), "{}"));
        PortableProfileImporter::Result result;
        QString error;
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(
            PortableProfileImporter::FailurePoint::InterruptAfterDestinationBackup), result, error));
        QVERIFY(error.contains(QStringLiteral("hard interruption")));
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/new-file.txt"), "keep me"));
        const auto recreated = treeDigest(fixture.destination);
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
        QCOMPARE(treeDigest(fixture.destination), recreated);
    }

    void recoveryResumesRestoreAfterEveryStep_data()
    {
        QTest::addColumn<QString>("stoppedAt");
        QTest::newRow("restoring recorded") << QStringLiteral("before rename");
        QTest::newRow("backup restored") << QStringLiteral("after rename");
        QTest::newRow("stage removed") << QStringLiteral("after stage removal");
    }

    void recoveryResumesRestoreAfterEveryStep()
    {
        QFETCH(QString, stoppedAt);
        Fixture fixture;
        QVERIFY(QDir().mkpath(fixture.destination));
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/config.json"), "{}"));
        // Only a genuinely empty profile may enter the backup phase. Logs
        // are allowed and give the restored directory a distinct digest.
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/logs/startup.log"), "keep me"));
        const QByteArray original = treeDigest(fixture.destination);

        PortableProfileImporter::Result result;
        QString error;
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(
            PortableProfileImporter::FailurePoint::InterruptAfterDestinationBackup), result, error));
        QVERIFY(error.contains(QStringLiteral("hard interruption")));

        const QFileInfo destinationInfo(fixture.destination);
        const QString parent = destinationInfo.absolutePath();
        QJsonObject journal = readJournal(fixture.destination);
        QCOMPARE(journal.value(QStringLiteral("phase")).toString(),
                 QStringLiteral("destination-backed-up"));
        const QString stageRoot = parent + QLatin1Char('/')
            + journal.value(QStringLiteral("stageName")).toString();
        const QString backupRoot = parent + QLatin1Char('/')
            + journal.value(QStringLiteral("backupName")).toString();
        QVERIFY(QFileInfo::exists(stageRoot));
        QVERIFY(QFileInfo::exists(backupRoot));

        // Recovery records the restoring phase before the rollback rename, so
        // any stop after that point leaves this journal a retry must finish.
        journal.insert(QStringLiteral("phase"), QStringLiteral("restoring"));
        QVERIFY(writeJournal(fixture.destination, journal));
        if (stoppedAt != QStringLiteral("before rename")) {
            QVERIFY(QDir().rename(backupRoot, fixture.destination));
            if (stoppedAt == QStringLiteral("after stage removal"))
                QVERIFY(QDir(stageRoot).removeRecursively());
        }

        // Stop after recovery so a fresh import cannot replace the restored
        // empty destination. Database validation happens after recovery.
        QVERIFY(QFile::remove(fixture.source + QStringLiteral("/gamehq-data/gamehq.db")));
        error.clear();
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(treeDigest(fixture.destination), original);
        QVERIFY(!QFileInfo::exists(journalPathFor(fixture.destination)));
        QVERIFY(!QFileInfo::exists(stageRoot));
        QVERIFY(!hasImportLeftovers(fixture.destination));
        QVERIFY(!QFileInfo::exists(fixture.destination + QStringLiteral("/gamehq.db")));

        const QByteArray restored = treeDigest(fixture.destination);
        error.clear();
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
        QCOMPARE(treeDigest(fixture.destination), restored);
    }

    void recoveryFinishesPublishedCleanupWithoutReimport()
    {
        Fixture fixture;
        QVERIFY(execDatabase(fixture.source + QStringLiteral("/gamehq-data/gamehq.db"), {
            QStringLiteral("INSERT INTO captures VALUES (1, 'portable:/Captures/Game A/shot.png', NULL, NULL)"),
            QStringLiteral("INSERT INTO folders VALUES (1, 'portable:/Captures')")
        }));
        QVERIFY(QDir().mkpath(fixture.destination));
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/config.json"), "{}"));

        PortableProfileImporter::Result result;
        QString error;
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(
            PortableProfileImporter::FailurePoint::InterruptAfterPublish), result, error));
        QVERIFY(error.contains(QStringLiteral("hard interruption")));

        const QFileInfo destinationInfo(fixture.destination);
        const QString parent = destinationInfo.absolutePath();
        QJsonObject journal = readJournal(fixture.destination);
        QCOMPARE(journal.value(QStringLiteral("phase")).toString(),
                 QStringLiteral("destination-backed-up"));
        // Stop right after the published marker was written, before cleanup.
        journal.insert(QStringLiteral("phase"), QStringLiteral("published"));
        QVERIFY(writeJournal(fixture.destination, journal));
        const QString backupRoot = parent + QLatin1Char('/')
            + journal.value(QStringLiteral("backupName")).toString();
        QVERIFY(QFileInfo::exists(backupRoot));
        const QByteArray published = treeDigest(fixture.destination);

        error.clear();
        QVERIFY2(PortableProfileImporter::importProfile(fixture.options(), result, error),
                 qPrintable(error));
        QCOMPARE(treeDigest(fixture.destination), published);
        QVERIFY(QFileInfo(result.evidencePath).isFile());
        QCOMPARE(QJsonDocument::fromJson(readFile(result.evidencePath)).object()
                     .value(QStringLiteral("stageName")).toString(),
                 journal.value(QStringLiteral("stageName")).toString());
        QCOMPARE(result.captures, 1);
        QCOMPARE(result.games, 0);
        QCOMPARE(result.watchedFolders, 1);
        QCOMPARE(result.copiedSounds, 0);
        QVERIFY(!QFileInfo::exists(journalPathFor(fixture.destination)));
        QVERIFY(!QFileInfo::exists(backupRoot));
        QVERIFY(!hasImportLeftovers(fixture.destination));

        const QByteArray installed = treeDigest(fixture.destination);
        error.clear();
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
        QCOMPARE(treeDigest(fixture.destination), installed);
    }

    void recoveryRefusesUnverifiedPublishedRetry_data()
    {
        QTest::addColumn<QString>("destinationState");
        QTest::newRow("missing evidence") << QStringLiteral("missing");
        QTest::newRow("mismatched evidence") << QStringLiteral("mismatched");
        QTest::newRow("recreated destination") << QStringLiteral("recreated");
    }

    void recoveryRefusesUnverifiedPublishedRetry()
    {
        QFETCH(QString, destinationState);
        Fixture fixture;
        QVERIFY(QDir().mkpath(fixture.destination));
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/config.json"), "{}"));

        PortableProfileImporter::Result result;
        QString error;
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(
            PortableProfileImporter::FailurePoint::InterruptAfterPublish), result, error));
        QVERIFY(error.contains(QStringLiteral("hard interruption")));

        const QFileInfo destinationInfo(fixture.destination);
        const QString parent = destinationInfo.absolutePath();
        QJsonObject journal = readJournal(fixture.destination);
        journal.insert(QStringLiteral("phase"), QStringLiteral("published"));
        QVERIFY(writeJournal(fixture.destination, journal));
        const QString backupRoot = parent + QLatin1Char('/')
            + journal.value(QStringLiteral("backupName")).toString();
        const QString evidencePath = fixture.destination + QStringLiteral("/import-evidence.json");

        if (destinationState == QStringLiteral("missing")) {
            QVERIFY(QFile::remove(evidencePath));
        } else if (destinationState == QStringLiteral("mismatched")) {
            QJsonObject evidence = QJsonDocument::fromJson(readFile(evidencePath)).object();
            evidence.insert(QStringLiteral("stageName"),
                            QStringLiteral(".other.import-stage-") +
                                QUuid::createUuid().toString(QUuid::Id128));
            QVERIFY(writeFile(evidencePath, QJsonDocument(evidence).toJson()));
        } else {
            QVERIFY(QDir(fixture.destination).removeRecursively());
            QVERIFY(QDir().mkpath(fixture.destination));
            QVERIFY(writeFile(fixture.destination + QStringLiteral("/new-profile.txt"), "keep me"));
        }
        const QByteArray untouched = treeDigest(fixture.destination);

        error.clear();
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
        QVERIFY(error.contains(QStringLiteral("published")));
        QCOMPARE(treeDigest(fixture.destination), untouched);
        QVERIFY(QFileInfo::exists(backupRoot));
        QVERIFY(QFileInfo::exists(journalPathFor(fixture.destination)));

        error.clear();
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
        QCOMPARE(treeDigest(fixture.destination), untouched);
    }

    void recoveryRefusesAmbiguousRestoringState_data()
    {
        QTest::addColumn<QString>("state");
        QTest::addColumn<QString>("expectedError");
        QTest::newRow("backup and destination") << QStringLiteral("both") << QStringLiteral("restore");
        QTest::newRow("restore marker supersedes evidence")
            << QStringLiteral("evidence") << QStringLiteral("restore");
        QTest::newRow("nothing left") << QStringLiteral("neither") << QStringLiteral("backup");
    }

    void recoveryRefusesAmbiguousRestoringState()
    {
        QFETCH(QString, state);
        QFETCH(QString, expectedError);
        Fixture fixture;
        const QFileInfo destinationInfo(fixture.destination);
        const QString parent = destinationInfo.absolutePath();
        const QString stageName = QStringLiteral(".%1.import-stage-%2")
            .arg(destinationInfo.fileName(), QUuid::createUuid().toString(QUuid::Id128));
        const QString backupName = QStringLiteral(".%1.import-backup-%2")
            .arg(destinationInfo.fileName(), QUuid::createUuid().toString(QUuid::Id128));
        const bool staleEvidence = state == QStringLiteral("evidence");
        if (!staleEvidence)
            QVERIFY(QDir().mkpath(parent + QLatin1Char('/') + stageName));
        if (state == QStringLiteral("both") || staleEvidence) {
            QVERIFY(QDir().mkpath(parent + QLatin1Char('/') + backupName));
            QVERIFY(writeFile(parent + QLatin1Char('/') + backupName
                                  + QStringLiteral("/original-profile.txt"), "keep me"));
            QVERIFY(QDir().mkpath(fixture.destination));
            QVERIFY(writeFile(fixture.destination + QStringLiteral("/config.json"), "{}"));
            if (staleEvidence) {
                const QJsonObject evidence{{QStringLiteral("schemaVersion"), 1},
                                           {QStringLiteral("stageName"), stageName}};
                QVERIFY(writeFile(fixture.destination + QStringLiteral("/import-evidence.json"),
                                  QJsonDocument(evidence).toJson()));
            }
        }
        const QJsonObject journal {
            { QStringLiteral("schemaVersion"), 1 },
            { QStringLiteral("phase"), QStringLiteral("restoring") },
            { QStringLiteral("destinationExisted"), true },
            { QStringLiteral("stageName"), stageName },
            { QStringLiteral("backupName"), backupName }
        };
        QVERIFY(writeJournal(fixture.destination, journal));
        const bool destinationPresent = QFileInfo::exists(fixture.destination);
        const QByteArray destinationBefore = destinationPresent
            ? treeDigest(fixture.destination) : QByteArray();

        PortableProfileImporter::Result result;
        QString error;
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
        QVERIFY(error.contains(expectedError, Qt::CaseInsensitive));
        QCOMPARE(QFileInfo::exists(fixture.destination), destinationPresent);
        if (destinationPresent)
            QCOMPARE(treeDigest(fixture.destination), destinationBefore);
        QCOMPARE(QFileInfo::exists(parent + QLatin1Char('/') + stageName), !staleEvidence);
        if (destinationPresent)
            QCOMPARE(readFile(parent + QLatin1Char('/') + backupName
                              + QStringLiteral("/original-profile.txt")), QByteArray("keep me"));
        QVERIFY(QFileInfo::exists(journalPathFor(fixture.destination)));
    }

    void recoversInterruptionBeforeBackup_data()
    {
        QTest::addColumn<QString>("destinationState");
        QTest::newRow("absent") << QStringLiteral("absent");
        QTest::newRow("empty") << QStringLiteral("empty");
        QTest::newRow("populated") << QStringLiteral("populated");
    }

    void recoversInterruptionBeforeBackup()
    {
        QFETCH(QString, destinationState);
        Fixture fixture;
        QVERIFY(!QFileInfo::exists(fixture.destination));
        // A truly empty profile can legitimately be imported twice. Give
        // the successful retry real settings that the next run must keep.
        QVERIFY(writeFile(fixture.source + QStringLiteral("/gamehq-data/config.json"),
                          R"({"theme.active_skin":"light"})"));
        const QByteArray sourceBefore = treeDigest(fixture.source);
        const QString parent = QFileInfo(fixture.destination).absolutePath();
        const QString prefix = QStringLiteral(".%1.import-").arg(QFileInfo(fixture.destination).fileName());

        PortableProfileImporter::Result result;
        QString error;
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(
            PortableProfileImporter::FailurePoint::InterruptBeforeDestinationBackup), result, error));
        QVERIFY(error.contains(QStringLiteral("hard interruption")));
        QVERIFY(!QFileInfo::exists(fixture.destination));
        QCOMPARE(treeDigest(fixture.source), sourceBefore);

        if (destinationState == QStringLiteral("empty")) {
            QVERIFY(QDir().mkpath(fixture.destination));
        } else if (destinationState == QStringLiteral("populated")) {
            QVERIFY(QDir().mkpath(fixture.destination));
            QVERIFY(writeFile(fixture.destination + QStringLiteral("/config.json"), "{}"));
            QVERIFY(writeFile(fixture.destination + QStringLiteral("/new-file.txt"), "keep me"));
            const QByteArray recreated = treeDigest(fixture.destination);
            error.clear();
            QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
            QCOMPARE(treeDigest(fixture.destination), recreated);
            QVERIFY(!QFileInfo::exists(fixture.destination + QStringLiteral("/gamehq.db")));
            for (const QFileInfo& entry : QDir(parent).entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries))
                QVERIFY2(!entry.fileName().startsWith(prefix), qPrintable(entry.fileName()));
            return;
        }

        error.clear();
        QVERIFY2(PortableProfileImporter::importProfile(fixture.options(), result, error), qPrintable(error));
        QCOMPARE(treeDigest(fixture.source), sourceBefore);
        QVERIFY(QFileInfo(fixture.destination + QStringLiteral("/gamehq.db")).isFile());
        for (const QFileInfo& entry : QDir(parent).entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries))
            QVERIFY2(!entry.fileName().startsWith(prefix), qPrintable(entry.fileName()));

        // Retrying again must refuse the installed profile without changing it.
        const QByteArray installed = treeDigest(fixture.destination);
        error.clear();
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
        QCOMPARE(treeDigest(fixture.destination), installed);
    }

    void recoveryRefusesAmbiguousLegacyJournal()
    {
        Fixture fixture;
        const QFileInfo destinationInfo(fixture.destination);
        const QString stageName = QStringLiteral(".%1.import-stage-%2")
            .arg(destinationInfo.fileName(), QUuid::createUuid().toString(QUuid::Id128));
        const QString backupName = QStringLiteral(".%1.import-backup-%2")
            .arg(destinationInfo.fileName(), QUuid::createUuid().toString(QUuid::Id128));
        QVERIFY(QDir().mkpath(destinationInfo.absolutePath() + QLatin1Char('/') + stageName));
        const QJsonObject journal {
            { QStringLiteral("schemaVersion"), 1 },
            { QStringLiteral("phase"), QStringLiteral("staging") },
            { QStringLiteral("stageName"), stageName },
            { QStringLiteral("backupName"), backupName }
        };
        QVERIFY(writeFile(destinationInfo.absolutePath()
                              + QStringLiteral("/.%1.import-transaction.json").arg(destinationInfo.fileName()),
                          QJsonDocument(journal).toJson()));

        PortableProfileImporter::Result result;
        QString error;
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
        QVERIFY(error.contains(QStringLiteral("backup"), Qt::CaseInsensitive));
        QVERIFY(!QFileInfo::exists(fixture.destination));
        QVERIFY(QFileInfo::exists(destinationInfo.absolutePath() + QLatin1Char('/') + stageName));
    }

    void importsCleanSourceWithoutSqliteSidecars()
    {
        Fixture fixture;
        const QString databasePath = fixture.source + QStringLiteral("/gamehq-data/gamehq.db");
        QVERIFY(!QFileInfo::exists(databasePath + QStringLiteral("-wal")));
        QVERIFY(!QFileInfo::exists(databasePath + QStringLiteral("-shm")));
        QVERIFY(!QFileInfo::exists(databasePath + QStringLiteral("-journal")));
        const QByteArray sourceBefore = treeDigest(fixture.source);

        PortableProfileImporter::Result result;
        QString error;
        QVERIFY2(PortableProfileImporter::importProfile(fixture.options(), result, error), qPrintable(error));
        QCOMPARE(treeDigest(fixture.source), sourceBefore);
        const QString importedDb = fixture.destination + QStringLiteral("/gamehq.db");
        QVERIFY(QFileInfo::exists(importedDb));
        QVERIFY(!QFileInfo::exists(importedDb + QStringLiteral("-wal")));
        QVERIFY(!QFileInfo::exists(importedDb + QStringLiteral("-shm")));
        QVERIFY(!QFileInfo::exists(importedDb + QStringLiteral("-journal")));
    }

    void refusesPendingSqliteSidecars_data()
    {
        QTest::addColumn<QString>("sidecar");
        QTest::newRow("wal_committed_row") << QStringLiteral("wal");
        QTest::newRow("hot_rollback_journal") << QStringLiteral("journal");
        QTest::newRow("stale_wal_index") << QStringLiteral("shm");
    }

    void refusesPendingSqliteSidecars()
    {
        QFETCH(QString, sidecar);
        Fixture fixture;
        const QString databasePath = fixture.source + QStringLiteral("/gamehq-data/gamehq.db");
        if (sidecar == QStringLiteral("wal")) {
            QVERIFY(createWalOnlyCommittedRow(databasePath));
            // Inspect the fixture: the committed row is absent from the main
            // file alone and present once gamehq.db-wal travels with it.
            const QString inspectRoot = fixture.root.filePath(QStringLiteral("wal-inspect"));
            QVERIFY(QDir().mkpath(inspectRoot));
            const QString inspectDb = inspectRoot + QStringLiteral("/gamehq.db");
            QVERIFY(QFile::copy(databasePath, inspectDb));
            QCOMPARE(scalar(inspectDb, QStringLiteral(
                "SELECT COUNT(*) FROM captures WHERE id = 42")).toInt(), 0);
            QFile::remove(inspectDb + QStringLiteral("-wal"));
            QFile::remove(inspectDb + QStringLiteral("-shm"));
            QVERIFY(QFile::copy(databasePath + QStringLiteral("-wal"),
                                inspectDb + QStringLiteral("-wal")));
            QCOMPARE(scalar(inspectDb, QStringLiteral(
                "SELECT COUNT(*) FROM captures WHERE id = 42")).toInt(), 1);
        } else if (sidecar == QStringLiteral("journal")) {
            QByteArray journal("\xD9\xD5\x05\xF9\x20\xA1\x63\xD7", 8);
            journal.append(QByteArray(504, '\0'));
            QVERIFY(writeFile(databasePath + QStringLiteral("-journal"), journal));
        } else {
            QVERIFY(writeFile(databasePath + QStringLiteral("-shm"), QByteArray(32768, '\0')));
        }
        const QByteArray databaseBefore = readFile(databasePath);
        QVERIFY(QDir().mkpath(fixture.destination));
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/config.json"), "{}"));
        QVERIFY(writeFile(fixture.destination + QStringLiteral("/logs/startup.log"),
                          "preserve-empty-profile"));
        const QByteArray sourceBefore = treeDigest(fixture.source);
        const QByteArray destinationBefore = treeDigest(fixture.destination);

        PortableProfileImporter::Result result;
        QString error;
        QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
        QVERIFY2(error.contains(QStringLiteral("cannot be staged"), Qt::CaseInsensitive),
                 qPrintable(error));
        QCOMPARE(treeDigest(fixture.source), sourceBefore);
        QCOMPARE(readFile(databasePath), databaseBefore);
        QCOMPARE(treeDigest(fixture.destination), destinationBefore);
    }

    void refusesSourceChangeDuringStaging()
    {
        Fixture fixture;
        const QString databasePath = fixture.source + QStringLiteral("/gamehq-data/gamehq.db");
        const QByteArray databaseBefore = readFile(databasePath);
        const QString transactionPath = QDir(QFileInfo(fixture.destination).absolutePath())
            .filePath(QStringLiteral(".%1.import-transaction.json")
                          .arg(QFileInfo(fixture.destination).fileName()));
        const QString sidecarPath = databasePath + QStringLiteral("-wal");
        QAtomicInt mutated(0);
        QThread* mutator = QThread::create([&]() {
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < 10000) {
                if (QFileInfo::exists(transactionPath)) {
                    QFile file(sidecarPath);
                    if (file.open(QIODevice::WriteOnly)) {
                        file.write("pending-wal");
                        file.close();
                        mutated.storeRelease(1);
                    }
                    return;
                }
                QThread::yieldCurrentThread();
            }
        });
        mutator->start();

        PortableProfileImporter::Result result;
        QString error;
        const bool imported = PortableProfileImporter::importProfile(fixture.options(), result, error);
        mutator->wait();
        delete mutator;

        QCOMPARE(mutated.loadAcquire(), 1);
        QVERIFY(!imported);
        QVERIFY2(error.contains(QStringLiteral("changed during import"), Qt::CaseInsensitive),
                 qPrintable(error));
        QVERIFY(!QFileInfo::exists(fixture.destination));
        QCOMPARE(readFile(databasePath), databaseBefore);
        QVERIFY(QFileInfo::exists(sidecarPath));
    }

    void rejectsMalformedInputs()
    {
        {
            Fixture fixture;
            QVERIFY(writeFile(fixture.source + QStringLiteral("/gamehq-data/config.json"), "{"));
            PortableProfileImporter::Result result;
            QString error;
            QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
            QVERIFY(error.contains(QStringLiteral("malformed")));
        }
        {
            Fixture fixture;
            QVERIFY(QFile::remove(fixture.source + QStringLiteral("/gamehq-data/gamehq.db")));
            QVERIFY(writeFile(fixture.source + QStringLiteral("/gamehq-data/gamehq.db"), "not sqlite"));
            PortableProfileImporter::Result result;
            QString error;
            QVERIFY(!PortableProfileImporter::importProfile(fixture.options(), result, error));
            QVERIFY(!error.isEmpty());
        }
    }
};

QTEST_MAIN(TestPortableProfileImporter)
#include "tst_portableprofileimporter.moc"
