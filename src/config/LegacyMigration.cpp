#include "config/LegacyMigration.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace LegacyMigration
{

QString adoptDirectory(const QString& current, const QStringList& legacyPaths)
{
    for (const QString& legacy : legacyPaths) {
        if (!QFileInfo::exists(current) && QFileInfo::exists(legacy))
            QDir().rename(legacy, current);
        // Re-checked: a failed rename must not strand the old data.
        if (!QFileInfo::exists(current) && QFileInfo::exists(legacy))
            return legacy;
    }
    return current;
}

QString adoptFile(const QString& current, const QStringList& legacyPaths)
{
    // SQLite keeps uncommitted or not-yet-checkpointed pages in sidecar files
    // named after the database; leaving them under the old name would lose
    // that data or, worse, pair them with the wrong file later.
    static const QStringList kSidecars{QStringLiteral("-journal"), QStringLiteral("-wal"),
                                       QStringLiteral("-shm")};
    for (const QString& legacy : legacyPaths) {
        if (QFile::exists(current))
            return current;
        if (!QFile::exists(legacy))
            continue;
        // Sidecars move first and the database last, so a half-done move is
        // undone completely and the legacy set keeps working in place.
        QStringList moved;
        bool ok = true;
        for (const QString& suffix : kSidecars) {
            if (!QFile::exists(legacy + suffix))
                continue;
            if (QFile::exists(current + suffix) || !QFile::rename(legacy + suffix, current + suffix)) {
                ok = false;
                break;
            }
            moved << suffix;
        }
        if (ok && QFile::rename(legacy, current))
            return current;
        for (const QString& suffix : moved)
            QFile::rename(current + suffix, legacy + suffix);
        return legacy;
    }
    return current;
}

QString preferExisting(const QString& current, const QStringList& legacyPaths)
{
    if (QFileInfo::exists(current))
        return current;
    for (const QString& legacy : legacyPaths) {
        if (QFileInfo::exists(legacy))
            return legacy;
    }
    return current;
}

} // namespace LegacyMigration
