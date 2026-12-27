#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

// Deterministic planning helpers for the startup library repair pass of
// CaptureDatabase::migrate(). Nothing here touches the database or the disk:
// the repair pass gathers what it found (stored paths, their repaired
// spellings, whether a thumbnail exists) and asks these functions what to
// write. That keeps duplicate and path decisions pure and order-stable, so
// they can be tested without a library on disk.
namespace CaptureRepairPlan
{
    // One live captures row as the duplicate collapse sees it.
    struct CaptureRow
    {
        int id = -1;
        QString path;           // stored file_path
        QString canonicalPath;  // repaired spelling of file_path
        QString thumbnailPath;  // repaired thumbnail_path (empty when none)
        bool favorite = false;
        bool thumbnailExists = false;   // thumbnailPath exists on disk
    };

    // What the collapse writes to the surviving row.
    struct DuplicateMerge
    {
        int winnerIndex = 0;
        bool favorite = false;   // true when any row of the group was a favorite
        QString thumbnailPath;   // first row whose repaired thumbnail exists
    };

    // Chooses the surviving row of one duplicate group and merges its state:
    // the canonical spelling wins, then a row with a thumbnail. Ties keep the
    // earlier row, so the same rows always produce the same plan.
    inline DuplicateMerge planDuplicateMerge(const QVector<CaptureRow>& rows)
    {
        DuplicateMerge merge;
        if (rows.isEmpty())
            return merge;
        const QString& canonicalPath = rows.first().canonicalPath;
        int winnerIndex = 0;
        bool winnerIsCanonical =
            rows.first().path.compare(canonicalPath, Qt::CaseInsensitive) == 0;
        for (int i = 1; i < rows.size(); ++i) {
            const bool candidateIsCanonical =
                rows[i].path.compare(canonicalPath, Qt::CaseInsensitive) == 0;
            if ((candidateIsCanonical && !winnerIsCanonical)
                || (candidateIsCanonical == winnerIsCanonical && rows[i].thumbnailExists
                    && !rows[winnerIndex].thumbnailExists)) {
                winnerIndex = i;
                winnerIsCanonical = candidateIsCanonical;
            }
        }
        merge.winnerIndex = winnerIndex;
        for (int i = 0; i < rows.size(); ++i) {
            merge.favorite = merge.favorite || rows[i].favorite;
            if (merge.thumbnailPath.isEmpty() && rows[i].thumbnailExists)
                merge.thumbnailPath = rows[i].thumbnailPath;
        }
        return merge;
    }

    // A group has nothing to do only when it is one row that already carries
    // its canonical spelling; anything else needs a rename, a tombstone or both.
    inline bool duplicateGroupNeedsRepair(const QVector<CaptureRow>& rows)
    {
        return rows.size() != 1 || rows.first().path != rows.first().canonicalPath;
    }

    // One-time brand-path compatibility for databases created by earlier
    // brands. The filesystem migration renames the managed roots; these keep
    // absolute paths in existing gallery rows aligned with their new locations
    // and relabel captures written by the old brands.
    inline QStringList brandPathRewriteStatements()
    {
        return {
            QStringLiteral("UPDATE captures SET thumbnail_path = replace(thumbnail_path, '/playhq-data/', '/gamehq-data/') WHERE thumbnail_path LIKE '%/playhq-data/%'"),
            QStringLiteral("UPDATE captures SET thumbnail_path = replace(thumbnail_path, '\\playhq-data\\', '\\gamehq-data\\') WHERE thumbnail_path LIKE '%\\playhq-data\\%'"),
            QStringLiteral("UPDATE games SET icon_path = replace(icon_path, '/playhq-data/', '/gamehq-data/') WHERE icon_path LIKE '%/playhq-data/%'"),
            QStringLiteral("UPDATE games SET icon_path = replace(icon_path, '\\playhq-data\\', '\\gamehq-data\\') WHERE icon_path LIKE '%\\playhq-data\\%'"),
            QStringLiteral("UPDATE captures SET thumbnail_path = replace(thumbnail_path, '/saveplay-data/', '/gamehq-data/') WHERE thumbnail_path LIKE '%/saveplay-data/%'"),
            QStringLiteral("UPDATE captures SET thumbnail_path = replace(thumbnail_path, '\\saveplay-data\\', '\\gamehq-data\\') WHERE thumbnail_path LIKE '%\\saveplay-data\\%'"),
            QStringLiteral("UPDATE games SET icon_path = replace(icon_path, '/saveplay-data/', '/gamehq-data/') WHERE icon_path LIKE '%/saveplay-data/%'"),
            QStringLiteral("UPDATE games SET icon_path = replace(icon_path, '\\saveplay-data\\', '\\gamehq-data\\') WHERE icon_path LIKE '%\\saveplay-data\\%'"),
            QStringLiteral("UPDATE captures SET source = 'GameHQ' WHERE source IN ('PlayHQ', 'SavePlay')"),
        };
    }

    // Package-owned columns whose stored paths are renormalized after a
    // move/rename of the data roots.
    struct PathColumn
    {
        const char* table;
        const char* id;
        const char* column;
    };

    inline QVector<PathColumn> pathColumns()
    {
        return {
            { "captures", "id", "thumbnail_path" },
            { "games", "id", "icon_path" },
            { "folders", "id", "path" },
        };
    }

    inline QString pathSelectStatement(const PathColumn& spec)
    {
        return QStringLiteral("SELECT %1, %2 FROM %3 WHERE %2 IS NOT NULL AND %2 != ''")
            .arg(QString::fromLatin1(spec.id), QString::fromLatin1(spec.column),
                 QString::fromLatin1(spec.table));
    }

    inline QString pathUpdateStatement(const PathColumn& spec)
    {
        return QStringLiteral("UPDATE %1 SET %2 = :path WHERE %3 = :id")
            .arg(QString::fromLatin1(spec.table), QString::fromLatin1(spec.column),
                 QString::fromLatin1(spec.id));
    }

    // Only rows whose stored value changes are written, so an unchanged
    // library starts without a single write.
    inline bool pathNeedsRewrite(const QString& storedValue, const QString& repairedValue)
    {
        return repairedValue != storedValue;
    }

    // folders.path is UNIQUE: a repaired folder path that is already registered
    // is the same folder under its old spelling, so the rows are merged instead
    // of updated into a constraint failure.
    inline bool pathColumnMergesOnCollision(const PathColumn& spec)
    {
        return qstrcmp(spec.table, "folders") == 0;
    }
} // namespace CaptureRepairPlan
