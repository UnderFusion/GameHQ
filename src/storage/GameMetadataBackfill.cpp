#include "storage/GameMetadataBackfill.h"

#include "config/Paths.h"
#include "core/GameIdentity.h"
#include "storage/GameIconCache.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSqlError>
#include <QSqlQuery>
#include <QTextStream>
#include <QVariant>
#include <QDebug>

namespace
{
bool updateGameExecutable(QSqlDatabase& db, int gameId, const QString& executablePath)
{
    if (gameId < 0 || executablePath.isEmpty() || !QFileInfo::exists(executablePath))
        return true;

    const QString iconPath = Paths::toStoredPath(GameIconCache::iconPathForExecutable(executablePath));
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "UPDATE games SET executable_path = :exe, icon_path = COALESCE(:icon, icon_path), "
        "last_seen_at = :seen WHERE id = :id"));
    q.bindValue(QStringLiteral(":exe"), executablePath);
    q.bindValue(QStringLiteral(":icon"), iconPath.isEmpty() ? QVariant() : QVariant(iconPath));
    q.bindValue(QStringLiteral(":seen"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    q.bindValue(QStringLiteral(":id"), gameId);
    if (!q.exec()) {
        qWarning() << "DB: could not backfill game executable/icon:" << q.lastError().text();
        return false;
    }
    return true;
}

const QRegularExpression& detectorLineRegex()
{
    static const QRegularExpression re(
        QStringLiteral(R"(GameDetector title candidates for .* \| steam: ([^|]+) \| window: ([^|]+) \| ProductName: ([^|]+) \| FileDescription: ([^|]+) \| fromExe: ([^|]+) \| path: (.+)$)"));
    return re;
}

// Capture index per rank (RankFromExe, RankProduct, RankSteam, RankWindow).
constexpr int kCaptureForRank[] = { 5, 3, 1, 2 };
constexpr int kRankCount = 4;
constexpr int kRankProduct = 1;

// The writer closes the file right before the line is logged. A second or two
// the other way covers file systems with coarse timestamps.
constexpr qint64 kWrittenBeforeLogMs = 10000;
constexpr qint64 kWrittenAfterLogMs = 2000;

const QRegularExpression& savedScreenshotRegex()
{
    static const QRegularExpression re(QStringLiteral(
        R"re(^(\S+) INF Screenshot: saved "((?:[^"\\]|\\.)+)" .* (\d+) bytes encode\+write )re"));
    return re;
}
} // namespace

QHash<int, QString> GameMetadataBackfill::selectBestPaths(
    const QStringList& logLines, const QVector<Target>& targets,
    const std::function<bool(const QString&)>& pathExists)
{
    struct Best { QString path; int rank = kRankCount; };
    QHash<int, Best> best;   // game id -> best evidence seen so far
    const QRegularExpression& re = detectorLineRegex();

    for (const QString& line : logLines) {
        const auto m = re.match(line);
        if (!m.hasMatch())
            continue;

        const QString path = m.captured(6).trimmed();
        if (path == QLatin1String("<none>") || !pathExists(path))
            continue;

        for (int rank = 0; rank < kRankCount; ++rank) {
            const QString name = m.captured(kCaptureForRank[rank]).trimmed();
            if (name.isEmpty() || name == QLatin1String("<none>"))
                continue;
            const QString key = GameIdentity::key(name);
            if (key.isEmpty())
                continue;

            for (const Target& target : targets) {
                if (target.key != key)
                    continue;
                Best& current = best[target.id];
                if (rank < current.rank)
                    current = { path, rank };
            }
        }

        // FileDescription is the same strength as ProductName but lives in its
        // own capture, so it gets a second pass at that rank.
        const QString description = m.captured(4).trimmed();
        if (!description.isEmpty() && description != QLatin1String("<none>")) {
            const QString key = GameIdentity::key(description);
            if (!key.isEmpty()) {
                for (const Target& target : targets) {
                    if (target.key != key)
                        continue;
                    Best& current = best[target.id];
                    if (kRankProduct < current.rank)
                        current = { path, kRankProduct };
                }
            }
        }
    }

    QHash<int, QString> result;
    for (auto it = best.constBegin(); it != best.constEnd(); ++it) {
        if (!it.value().path.isEmpty())
            result.insert(it.key(), it.value().path);
    }
    return result;
}

bool GameMetadataBackfill::run(QSqlDatabase& db, const QString& logFilePath)
{
    QFile log(logFilePath.isEmpty() ? Paths::logsDir() + QStringLiteral("/gamehq.log") : logFilePath);
    // No log to mine is a normal state, not a repair failure.
    if (!log.open(QIODevice::ReadOnly | QIODevice::Text))
        return true;

    QVector<Target> missing;
    struct MissingGame { int id; QString name; };
    QVector<MissingGame> missingNames;
    QSqlQuery games(db);
    games.prepare(QStringLiteral(
        "SELECT id, display_name FROM games "
        "WHERE (executable_path IS NULL OR executable_path = '') "
        "   OR (icon_path IS NULL OR icon_path = '')"));
    if (!games.exec()) {
        qWarning() << "DB: could not list games for metadata backfill:" << games.lastError().text();
        return false;
    }
    while (games.next()) {
        const int id = games.value(0).toInt();
        const QString name = games.value(1).toString();
        missing.append({ id, GameIdentity::key(name) });
        missingNames.append({ id, name });
    }
    if (missing.isEmpty())
        return true;

    QStringList lines;
    QTextStream in(&log);
    while (!in.atEnd())
        lines.append(in.readLine());

    const QHash<int, QString> best = selectBestPaths(
        lines, missing, [](const QString& path) { return QFileInfo::exists(path); });

    int updates = 0;
    for (const MissingGame& game : missingNames) {
        const auto it = best.constFind(game.id);
        if (it == best.constEnd())
            continue;
        if (!updateGameExecutable(db, game.id, it.value()))
            return false;
        qInfo() << "DB: backfilled game icon from historical detection for"
                << game.name << "->" << it.value();
        ++updates;
    }

    if (updates > 0)
        qInfo() << "DB: backfilled" << updates << "game icon(s) from gamehq.log";
    return true;
}

bool GameMetadataBackfill::claimLoggedScreenshots(QSqlDatabase& db, const QStringList& logDirectories)
{
    QHash<QString, int> imported;   // stored path, case-folded -> capture id
    QSqlQuery q(db);
    if (!q.exec(QStringLiteral("SELECT id, file_path FROM captures WHERE source = 'Imported' "
                               "AND type = 'screenshot' AND deleted_at IS NULL"))) {
        qWarning() << "DB: could not list imported screenshots:" << q.lastError().text();
        return false;
    }
    while (q.next())
        imported.insert(q.value(1).toString().toCaseFolded(), q.value(0).toInt());
    if (imported.isEmpty())
        return true;

    int claimed = 0;
    for (const QString& directory : logDirectories) {
        const QDir logs(directory);
        for (const QString& name : logs.entryList({ QStringLiteral("gamehq*.log") }, QDir::Files)) {
            QFile log(logs.filePath(name));
            if (!log.open(QIODevice::ReadOnly))
                continue;
            while (!log.atEnd()) {
                const QByteArray line = log.readLine();
                if (!line.contains("Screenshot: saved "))
                    continue;
                const auto match = savedScreenshotRegex().match(QString::fromUtf8(line));
                if (!match.hasMatch())
                    continue;
                const QString path = match.captured(2).replace(QLatin1String("\\\\"), QLatin1String("\\"));
                const auto it = imported.constFind(Paths::toStoredPath(path).toCaseFolded());
                if (it == imported.cend())
                    continue;
                const QFileInfo file(path);
                const qint64 writtenBefore = file.lastModified().msecsTo(
                    QDateTime::fromString(match.captured(1), Qt::ISODateWithMs));
                if (!file.isFile() || file.size() != match.captured(3).toLongLong()
                    || writtenBefore > kWrittenBeforeLogMs || writtenBefore < -kWrittenAfterLogMs)
                    continue;
                QSqlQuery claim(db);
                claim.prepare(QStringLiteral("UPDATE captures SET source = 'GameHQ' WHERE id = :id"));
                claim.bindValue(QStringLiteral(":id"), *it);
                if (!claim.exec()) {
                    qWarning() << "DB: could not correct a screenshot's origin:"
                               << claim.lastError().text();
                    return false;
                }
                imported.erase(it);
                ++claimed;
            }
        }
    }
    if (claimed > 0)
        qInfo() << "DB:" << claimed << "screenshot(s) GameHQ logged as its own were listed as imported";
    return true;
}
