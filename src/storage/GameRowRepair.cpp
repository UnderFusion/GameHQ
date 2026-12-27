#include "storage/GameRowRepair.h"
#include "core/GameIdentity.h"
#include "core/GamePins.h"
#include "storage/SqlTransaction.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>
#include <QVector>

#include <optional>
#include <string>

#include <windows.h>

namespace
{
// settings key: absent until the unused rows are gone, then "removed" until the
// file was compacted, then "done".
const QString kUnusedGamesState = QStringLiteral("internal.unused_games_cleanup");

QString setting(QSqlDatabase& db, const QString& key)
{
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT value FROM settings WHERE key = :k"));
    q.bindValue(QStringLiteral(":k"), key);
    return q.exec() && q.next() ? q.value(0).toString() : QString();
}

bool setSetting(QSqlDatabase& db, const QString& key, const QString& value)
{
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT INTO settings (key, value) VALUES (:k, :v) "
                             "ON CONFLICT(key) DO UPDATE SET value = excluded.value"));
    q.bindValue(QStringLiteral(":k"), key);
    q.bindValue(QStringLiteral(":v"), value);
    if (q.exec())
        return true;
    qWarning() << "DB: could not record" << key << q.lastError().text();
    return false;
}

// A consistent copy, on the device before it gets its final name: SQLite does
// not flush what VACUUM INTO writes.
bool backUpDatabase(QSqlDatabase& db, const QString& target)
{
    const QString pending = target + QStringLiteral(".part");
    if (QFile::exists(pending) && !QFile::remove(pending)) {
        qWarning() << "DB: could not replace the unfinished backup" << pending;
        return false;
    }
    QSqlQuery copy(db);
    copy.prepare(QStringLiteral("VACUUM INTO :path"));
    copy.bindValue(QStringLiteral(":path"), pending);
    if (!copy.exec()) {
        qWarning() << "DB: backup failed:" << copy.lastError().text();
        QFile::remove(pending);
        return false;
    }
    const std::wstring from = QDir::toNativeSeparators(pending).toStdWString();
    const std::wstring to = QDir::toNativeSeparators(target).toStdWString();
    const HANDLE file = CreateFileW(from.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    const bool flushed = file != INVALID_HANDLE_VALUE && FlushFileBuffers(file);
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
    if (flushed && MoveFileExW(from.c_str(), to.c_str(),
                               MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    qWarning() << "DB: could not finish the backup" << target;
    QFile::remove(pending);
    return false;
}

// Ids of the rows nothing refers to; nullopt when the database cannot be read.
std::optional<QVector<int>> unusedGames(QSqlDatabase& db, const QStringList& pinnedKeys)
{
    QSet<QString> keptKeys(pinnedKeys.cbegin(), pinnedKeys.cend());
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral(
            "SELECT target_key FROM mapping_assignments WHERE target_kind = 'game'"))) {
        qWarning() << "DB: could not list game presets:" << q.lastError().text();
        return std::nullopt;
    }
    while (q.next())
        keptKeys.insert(q.value(0).toString());
    // Only an executable of the same file name can match a key, so no other
    // path has to be resolved on disk.
    QSet<QString> keptFileNames;
    for (const QString& key : std::as_const(keptKeys))
        keptFileNames.insert(QFileInfo(key).fileName().toLower());

    if (!q.exec(QStringLiteral(
            "SELECT id, executable_path FROM games "
            "WHERE id NOT IN (SELECT game_id FROM captures WHERE game_id IS NOT NULL) "
            "AND id NOT IN (SELECT game_row_id FROM mapping_assignments "
            "               WHERE game_row_id IS NOT NULL)"))) {
        qWarning() << "DB: could not list unused games:" << q.lastError().text();
        return std::nullopt;
    }
    QVector<int> unused;
    QHash<QString, QString> keyOf;   // thousands of rows share a few executables
    while (q.next()) {
        const int id = q.value(0).toInt();
        const QString executable = q.value(1).toString().trimmed();
        if (!executable.isEmpty()
            && !keptFileNames.contains(QFileInfo(executable).fileName().toLower())) {
            unused.append(id);
            continue;
        }
        const QString cacheKey = executable.isEmpty() ? QString::number(id) : executable;
        auto key = keyOf.constFind(cacheKey);
        if (key == keyOf.cend())
            key = keyOf.insert(cacheKey, GamePins::key(id, executable));
        if (!keptKeys.contains(*key))
            unused.append(id);
    }
    if (q.lastError().isValid()) {
        qWarning() << "DB: could not list unused games:" << q.lastError().text();
        return std::nullopt;
    }
    return unused;
}
} // namespace

bool GameRowRepair::isBetterDisplayName(const QString& candidate, const QString& current)
{
    if (current.isEmpty())
        return true;
    if (GameIdentity::hasFolderForbiddenChar(candidate) != GameIdentity::hasFolderForbiddenChar(current))
        return GameIdentity::hasFolderForbiddenChar(candidate);
    return candidate.size() > current.size();
}

bool GameRowRepair::normalizeDuplicateNames(QSqlDatabase& db)
{
    struct Row { int id; QString name; };
    QVector<Row> rows;

    QSqlQuery q(QStringLiteral("SELECT id, display_name FROM games ORDER BY id"), db);
    if (q.lastError().isValid()) {
        qWarning() << "DB: could not list games for duplicate repair:" << q.lastError().text();
        return false;
    }
    while (q.next())
        rows.append({ q.value(0).toInt(), q.value(1).toString() });

    for (int i = 0; i < rows.size(); ++i) {
        if (rows.at(i).id < 0)
            continue;

        int preferredId = rows.at(i).id;
        QString preferredName = rows.at(i).name;
        const QString key = GameIdentity::key(preferredName);

        for (int j = i + 1; j < rows.size(); ++j) {
            if (rows.at(j).id < 0 || rows.at(j).id == preferredId || GameIdentity::key(rows.at(j).name) != key)
                continue;

            int duplicateId = rows.at(j).id;
            QString duplicateName = rows.at(j).name;
            if (isBetterDisplayName(duplicateName, preferredName)) {
                duplicateId = preferredId;
                duplicateName = preferredName;
                preferredId = rows.at(j).id;
                preferredName = rows.at(j).name;
            }

            QSqlQuery updateCaptures(db);
            updateCaptures.prepare(QStringLiteral(
                "UPDATE captures SET game_id = :keep WHERE game_id = :drop"));
            updateCaptures.bindValue(QStringLiteral(":keep"), preferredId);
            updateCaptures.bindValue(QStringLiteral(":drop"), duplicateId);
            if (!updateCaptures.exec()) {
                qWarning() << "DB: could not merge duplicate game captures:"
                           << updateCaptures.lastError().text();
                return false;
            }

            QSqlQuery deleteGame(db);
            deleteGame.prepare(QStringLiteral("DELETE FROM games WHERE id = :id"));
            deleteGame.bindValue(QStringLiteral(":id"), duplicateId);
            if (!deleteGame.exec()) {
                // The captures were already repointed, so stopping here without
                // a rollback would strand them on a game row that no longer
                // means anything. Let the caller roll the transaction back.
                qWarning() << "DB: could not delete duplicate game:"
                           << deleteGame.lastError().text();
                return false;
            }

            qInfo() << "DB: merged duplicate game" << duplicateName
                    << "into" << preferredName;
            for (Row& row : rows) {
                if (row.id == duplicateId)
                    row.id = -1;
            }
        }

        // A later winner is still present in rows. Appending it again would
        // let the next pass merge that game with itself.
    }
    return true;
}

QString GameRowRepair::backupPath(const QString& databasePath)
{
    return databasePath + QStringLiteral(".before-game-cleanup");
}

int GameRowRepair::removeUnusedGames(QSqlDatabase& db, const QStringList& pinnedKeys)
{
    const QString done = QStringLiteral("done");
    const QString removed = QStringLiteral("removed");
    const QString state = setting(db, kUnusedGamesState);
    if (state == done)
        return 0;

    int count = 0;
    if (state != removed) {
        const std::optional<QVector<int>> unused = unusedGames(db, pinnedKeys);
        if (!unused)
            return -1;
        if (unused->isEmpty())
            return setSetting(db, kUnusedGamesState, done) ? 0 : -1;
        if (!backUpDatabase(db, backupPath(db.databaseName())))
            return -1;

        SqlTransaction transaction(db);
        if (!transaction.beginImmediate()) {
            qWarning() << "DB: could not start the unused game cleanup:" << db.lastError().text();
            return -1;
        }
        QSqlQuery remove(db);
        remove.prepare(QStringLiteral("DELETE FROM games WHERE id = :id"));
        for (const int id : *unused) {
            remove.bindValue(QStringLiteral(":id"), id);
            if (!remove.exec()) {
                qWarning() << "DB: could not remove an unused game:" << remove.lastError().text();
                return -1;
            }
        }
        remove.finish();
        if (!setSetting(db, kUnusedGamesState, removed) || !transaction.commit())
            return -1;
        count = int(unused->size());
        qInfo() << "DB: removed" << count << "unused game rows; the previous database is kept as"
                << backupPath(db.databaseName());
    }

    // SQLite rebuilds the file under its own journal, so an interruption or a
    // full disk leaves the current one intact.
    QSqlQuery compact(db);
    if (!compact.exec(QStringLiteral("VACUUM")))
        qWarning() << "DB: could not compact the database, retrying at the next start:"
                   << compact.lastError().text();
    else
        setSetting(db, kUnusedGamesState, done);
    return count;
}
