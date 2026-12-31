#include "storage/ImportedCaptureCleanup.h"

#include "config/Paths.h"
#include "core/PathContainment.h"
#include "core/ThumbnailCachePath.h"
#include "storage/LibraryRevision.h"
#include "storage/SqlTransaction.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>

#include <algorithm>

namespace ImportedCaptureCleanup
{
namespace
{
struct Folder { qint64 id; QString path; };
struct Capture {
    qint64 id;
    QString path;
    QString thumbnail;
    bool imported;
    bool favorite;
    bool video;
};

QString pathKey(const QString& path)
{
    const QString native = QDir::toNativeSeparators(path);
    std::filesystem::path full;
    if (!path_containment::detail::win32FullPath(
            std::filesystem::path(native.toStdWString()), full))
        return {};
    QString key = QDir::fromNativeSeparators(QString::fromStdWString(full.native()));
    // Extended path notation and ordinary Win32 paths can refer to the same entry.
    if (key.startsWith(QLatin1String("//?/UNC/"), Qt::CaseInsensitive))
        key.replace(0, 8, QLatin1String("//"));
    else if (key.startsWith(QLatin1String("//?/")))
        key.remove(0, 4);
    if (key.startsWith(QLatin1String("//./")))
        return {};
    return QDir::cleanPath(key).toCaseFolded();
}

bool within(const QString& path, const QString& root)
{
    return !root.isEmpty() && (path == root || path.startsWith(
        root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/')));
}

void protectRoot(QStringList& roots, const QString& path)
{
    for (const QString& candidate : {path, QFileInfo(path).canonicalFilePath()}) {
        const QString key = pathKey(candidate);
        if (!key.isEmpty() && !roots.contains(key))
            roots.append(key);
    }
}

qint64 dataVersion(QSqlDatabase& db)
{
    QSqlQuery query(db);
    return query.exec(QStringLiteral("PRAGMA data_version")) && query.next()
        ? query.value(0).toLongLong() : -1;
}

bool exec(QSqlQuery& query, const QString& sql)
{
    if (query.exec(sql))
        return true;
    qWarning() << "Import cleanup:" << query.lastError();
    return false;
}

bool execute(QSqlQuery& query)
{
    if (query.exec())
        return true;
    qWarning() << "Import cleanup:" << query.lastError();
    return false;
}

Result cleanup(QSqlDatabase& db, const QStringList& managedRoots, const QString& cache,
               const Request& request, const std::atomic_bool& canceled, bool& retry)
{
    const bool unwatch = request.kind == Kind::Unwatch;
    const bool selectCaptures = !unwatch || request.cleanOnUnwatch;
    const bool includeFavorites = !unwatch && request.includeFavorites;
    const qint64 version = dataVersion(db);
    if (version < 0)
        return {};

    QList<Folder> folders;
    QSqlQuery query(db);
    if (!exec(query, QStringLiteral("SELECT id, path FROM folders WHERE is_watched = 1 ORDER BY id")))
        return {};
    while (query.next())
        folders.append({query.value(0).toLongLong(), query.value(1).toString()});
    if (query.lastError().isValid())
        return {};
    query.finish();

    // Read quickly, then release the read cursor before any path or cache work.
    // Tombstones deliberately participate: otherwise they block re-import.
    QList<Capture> captures;
    if (selectCaptures) {
        if (!exec(query, QStringLiteral("SELECT id, file_path, thumbnail_path, source, "
                                        "is_favorite, type FROM captures ORDER BY id")))
            return {};
        while (query.next()) {
            if (canceled.load())
                return {};
            captures.append({query.value(0).toLongLong(), query.value(1).toString(),
                             query.value(2).toString(), query.value(3).toString() == QLatin1String("Imported"),
                             query.value(4).toBool(), query.value(5).toString() == QLatin1String("video")});
        }
        if (query.lastError().isValid())
            return {};
        query.finish();
    }

    const QString removedRoot = unwatch ? pathKey(request.folder) : QString();
    qint64 folderId = -1;
    QString originalRemovedRoot;
    if (unwatch) {
        const QString stored = Paths::toStoredPath(request.folder);
        for (const Folder& folder : folders) {
            if (folder.path == stored) {
                folderId = folder.id;
                originalRemovedRoot = pathKey(Paths::fromStoredPath(folder.path));
                break;
            }
            if (folderId < 0 && !removedRoot.isEmpty()
                && pathKey(Paths::repairMovedPath(folder.path)) == removedRoot) {
                folderId = folder.id;
                originalRemovedRoot = pathKey(Paths::fromStoredPath(folder.path));
            }
        }
        if (removedRoot.isEmpty() || folderId < 0)
            return {};
    }

    QStringList protectedRoots;
    if (selectCaptures) {
        for (const QString& path : managedRoots) {
            if (canceled.load())
                return {};
            protectRoot(protectedRoots, path);
        }
        for (const Folder& folder : folders) {
            if (canceled.load())
                return {};
            if (folder.id != folderId) {
                protectRoot(protectedRoots, Paths::fromStoredPath(folder.path));
                protectRoot(protectedRoots, Paths::repairMovedPath(folder.path));
            }
        }
    }
    const auto covered = [&](const QString& key) {
        return std::any_of(protectedRoots.cbegin(), protectedRoots.cend(),
                           [&](const QString& root) { return within(key, root); });
    };
    const auto inRemovedFolder = [&](const QString& key) {
        return within(key, removedRoot) || within(key, originalRemovedRoot);
    };
    const Paths::MovedPathRepairer repairer;

    Result result;
    QList<qint64> selected;
    QCryptographicHash token(QCryptographicHash::Sha256);
    // Thumbnail paths are only candidates if the scanner's source hash
    // identifies them. Any row's source path (even a deleted row's) or
    // surviving reference vetoes removal.
    QHash<QString, QString> candidates;
    QSet<QString> protectedFiles;
    QSet<QString> protectedNames;
    QHash<QString, QString> canonicalParents;
    const QString cacheKey = pathKey(cache);
    const QString canonicalCache = QFileInfo(cache).canonicalFilePath();
    const QString canonicalCacheKey = pathKey(canonicalCache);
    const auto protectFile = [&](const QString& key) {
        if (within(key, cacheKey) || within(key, canonicalCacheKey)) {
            protectedFiles.insert(key);
            if (within(key, canonicalCacheKey) && key != canonicalCacheKey)
                protectedFiles.insert(cacheKey + key.mid(canonicalCacheKey.size()));
        }
    };
    for (const Capture& capture : captures) {
        if (canceled.load())
            return {};
        const QString path = Paths::fromStoredPath(capture.path);
        const QString key = pathKey(path);
        // The gallery may already see this old absolute path at its repaired
        // portable location. Neither spelling may be outside all protections
        // merely because the cleanup looked at the other one.
        const QString repaired = capture.imported && !covered(key) ? repairer.repair(capture.path) : path;
        const QString repairedKey = repaired == path ? key : pathKey(repaired);
        bool eligible = capture.imported && !key.isEmpty() && !covered(key) && !covered(repairedKey)
            && (!unwatch || inRemovedFolder(key) || inRemovedFolder(repairedKey));
        if (eligible && !protectedRoots.isEmpty()) {
            for (const QString& candidate : {path, repaired}) {
                const QString parent = QFileInfo(candidate).path();
                auto canonical = canonicalParents.find(parent);
                if (canonical == canonicalParents.end())
                    canonical = canonicalParents.insert(parent, pathKey(QFileInfo(parent).canonicalFilePath()));
                if (covered(*canonical)) {
                    eligible = false;
                    break;
                }
            }
        }
        if (eligible) {
            // ID and counts/favorite state must still match what the user saw.
            token.addData(QByteArray::number(capture.id));
            token.addData(capture.favorite ? ":f" : ":n");
            token.addData(capture.video ? ":v;" : ":s;");
            if (capture.favorite)
                ++(capture.video ? result.favoriteVideos : result.favoriteScreenshots);
            else
                ++(capture.video ? result.videos : result.screenshots);
        }
        const bool remove = eligible && (includeFavorites || !capture.favorite);
        if (remove)
            selected.append(capture.id);
        if (request.kind == Kind::Preview || canonicalCacheKey.isEmpty())
            continue;

        const QString storedThumb = Paths::fromStoredPath(capture.thumbnail);
        const QString thumbKey = pathKey(storedThumb);
        const QString expected = ThumbnailCachePath::forSource(path, cache);
        const QString expectedKey = pathKey(expected);
        protectFile(key);
        protectFile(repairedKey);
        protectedNames.insert(QFileInfo(key).fileName());
        protectedNames.insert(QFileInfo(repairedKey).fileName());
        if (remove) {
            if (thumbKey == expectedKey)
                candidates.insert(expectedKey, expected);
        } else {
            protectFile(thumbKey);
            protectFile(expectedKey);
            protectedNames.insert(QFileInfo(thumbKey).fileName());
        }
    }
    result.previewToken = token.result();
    result.status = Status::Ok;
    if (request.kind == Kind::Preview)
        return result;
    if (!unwatch && request.previewToken != result.previewToken) {
        result.status = Status::PreviewChanged;
        return result;
    }

    // Stage IDs in TEMP without holding the library's write lock. The short
    // final transaction removes the watch and all selected records together.
    if (!exec(query, QStringLiteral("CREATE TEMP TABLE IF NOT EXISTS import_cleanup_ids (id INTEGER PRIMARY KEY)"))
        || !exec(query, QStringLiteral("DELETE FROM temp.import_cleanup_ids")))
        return {};
    {
        SqlTransaction stage(db);
        if (!stage.begin() || !query.prepare(QStringLiteral("INSERT INTO temp.import_cleanup_ids VALUES (?)")))
            return {};
        for (qint64 id : std::as_const(selected)) {
            if (canceled.load())
                return {};
            query.bindValue(0, id);
            if (!execute(query))
                return {};
        }
        query.finish();
        if (!stage.commit())
            return {};
    }
    {
        SqlTransaction write(db);
        if (canceled.load() || !write.beginImmediate())
            return {};
        if (dataVersion(db) != version) {
            retry = true;
            return {};
        }
        if (unwatch) {
            if (!query.prepare(QStringLiteral("DELETE FROM folders WHERE id = ? AND is_watched = 1")))
                return {};
            query.bindValue(0, folderId);
            if (!execute(query) || query.numRowsAffected() != 1)
                return {};
        }
        if (!selected.isEmpty()) {
            QString sql = QStringLiteral("DELETE FROM captures WHERE id IN (SELECT id FROM temp.import_cleanup_ids) "
                                         "AND source = 'Imported'");
            if (!includeFavorites)
                sql += QStringLiteral(" AND is_favorite = 0");
            if (!exec(query, sql) || query.numRowsAffected() != selected.size())
                return {};
        }
        query.finish();
        if (canceled.load() || !write.commit())
            return {};
        LibraryRevision::noteOtherCommit();
    }
    result.unwatched = unwatch;
    result.removed = int(selected.size());

    for (auto it = candidates.cbegin(); it != candidates.cend() && !canceled.load(); ++it) {
        if (protectedFiles.contains(it.key()) || protectedNames.contains(QFileInfo(it.key()).fileName()))
            continue;
        const QFileInfo info(it.value());
        if (!info.isFile() || info.isSymLink() || info.isJunction())
            continue;
        const QString actual = pathKey(info.canonicalFilePath());
        if (!within(actual, canonicalCacheKey) || protectedFiles.contains(actual))
            continue;
        if (!QFile::remove(it.value())) {
            ++result.cacheFailures;
            qWarning() << "Import cleanup: could not remove thumbnail" << it.value();
        }
    }
    result.removedIds = std::move(selected);
    return result;
}
}

Result run(const QString& database, const QStringList& managedRoots, const QString& cache,
           const Request& request, const std::atomic_bool& canceled)
{
    if (canceled.load() || !QFileInfo(database).isFile())
        return {};
    const QString name = QUuid::createUuid().toString();
    Result result;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(database);
        db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=250"));
        if (db.open()) {
            QSqlQuery settings(db);
            if (exec(settings, QStringLiteral("PRAGMA foreign_keys = ON"))) {
                for (int attempt = 0; attempt < 3 && !canceled.load(); ++attempt) {
                    bool retry = false;
                    result = cleanup(db, managedRoots, cache, request, canceled, retry);
                    if (!retry)
                        break;
                }
            }
        } else {
            qWarning() << "Import cleanup: could not open library" << db.lastError();
        }
    }
    QSqlDatabase::removeDatabase(name);
    return result;
}
}
