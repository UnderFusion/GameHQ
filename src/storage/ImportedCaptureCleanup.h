#pragma once

#include <QByteArray>
#include <QStringList>

#include <atomic>

namespace ImportedCaptureCleanup
{
enum class Kind { Preview, Manual, Unwatch };
enum class Status { Ok, Failed, PreviewChanged };

struct Request {
    Kind kind = Kind::Preview;
    QString folder;
    bool cleanOnUnwatch = false;
    bool includeFavorites = false;
    QByteArray previewToken;
};

struct Result {
    Status status = Status::Failed;
    int screenshots = 0;
    int videos = 0;
    int favoriteScreenshots = 0;
    int favoriteVideos = 0;
    int removed = 0;
    int cacheFailures = 0;
    bool unwatched = false;
    QByteArray previewToken;
    QList<qint64> removedIds;
};

// Runs on a worker with its own SQLite connection. The caller serializes it
// with the scanner and keeps the configured roots stable until completion.
Result run(const QString& database, const QStringList& managedRoots,
           const QString& cache, const Request& request, const std::atomic_bool& canceled);
}
