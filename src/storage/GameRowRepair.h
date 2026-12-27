#pragma once

#include <QSqlDatabase>
#include <QString>
#include <QStringList>

class GameRowRepair
{
public:
    static bool isBetterDisplayName(const QString& candidate, const QString& current);
    // Returns false when a merge could not be completed, so the caller can roll
    // the whole startup repair back instead of committing a half-merged library.
    static bool normalizeDuplicateNames(QSqlDatabase& db);

    // One-time removal of the game rows older versions added for every window
    // in front. A row stays if any capture (a deleted one too) or mapping
    // assignment refers to it, or if its executable is pinned or has a preset.
    // The database is first copied to backupPath(), the rows go in one
    // transaction, and the file is compacted afterwards. A failed step changes
    // nothing and is tried again at the next start. Returns the removed rows,
    // or -1 on failure. Must not be called inside a transaction.
    static int removeUnusedGames(QSqlDatabase& db, const QStringList& pinnedKeys);
    static QString backupPath(const QString& databasePath);
};
