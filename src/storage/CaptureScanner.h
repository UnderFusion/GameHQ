#pragma once
#include "storage/CaptureDatabase.h"
#include "storage/ImportedCaptureCleanup.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QThreadPool>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>

class CaptureLocations;
class ThumbnailGate;

// Scans the managed captures root + watched folders for media files and
// registers new ones in the database (with thumbnails for images). Rows whose
// media is gone from disk are hidden through CaptureDatabase's session-only
// missing list, never deleted, and shown again once the file is back.
// Game inference: <root>/<Game>/(Screenshots|Clips)/file → "<Game>";
// otherwise the file's parent folder name; fallback "Unknown Game".
class CaptureScanner : public QObject
{
    Q_OBJECT
public:
    CaptureScanner(CaptureDatabase* db, CaptureLocations* locations,
                   QString thumbnailsDir, QObject* parent = nullptr);

    struct Root
    {
        QString path;     // cleaned, '/' separators
        QString source;   // "GameHQ" | "Imported"
    };

    // What one pass changed in the visible library.
    struct Delta
    {
        int added = 0;      // new rows
        int hidden = 0;     // media found missing
        int restored = 0;   // missing media found again
        // A brand-new file was too fresh to index (GameHQ may still be
        // committing it with richer metadata); rescan these roots later.
        bool deferred = false;
        bool failed = false;
        QStringList repaired;
        bool changed() const { return !repaired.isEmpty() || added > 0 || hidden > 0 || restored > 0; }
    };

    // Managed roots first, then watched folders, de-duplicated.
    QVector<Root> roots() const;

    ~CaptureScanner() override;

    // Shares failure memory and recording throttle with the live thumbnail
    // scheduler. Without it the scanner only remembers its own failures.
    void setThumbnailGate(std::shared_ptr<ThumbnailGate> gate) { m_thumbnailGate = std::move(gate); }

    // Synchronous full scan; returns number of newly added captures.
    int scanAll();
    // The same full scan without blocking the caller: the directory walk and
    // thumbnail decoding run on a worker, only the database writes come back
    // to this thread. Emits scanFinished(). A request while one runs is
    // folded into a single follow-up pass.
    void scanAllAsync();
    bool scanInProgress() const { return m_asyncRunning; }

    // Rescans only the given files and folders below the capture roots, or a
    // whole root (as reported by CaptureFolderWatcher). Captures of a touched
    // root that still have no thumbnail are tried again if they changed.
    // Files modified less than settleMs ago are left for a later pass so a
    // capture GameHQ is still committing is never indexed with less metadata.
    // That file is indexed once its size and mtime have stayed unchanged for
    // settleMs of our own elapsed time, so a writer whose clock runs ahead of
    // ours (or that moved back) cannot defer it forever.
    Delta reconcile(const QStringList& paths, qint64 settleMs);
    // reconcile() without blocking the caller, on the same single worker as
    // scanAllAsync(). While a pass runs, requests coalesce: paths are merged
    // into one follow-up pass, and a queued full scan absorbs them. A result
    // walked under a root set that has since changed is dropped and replaced
    // by a full scan. Emits foldersReconciled().
    void reconcileAsync(const QStringList& paths, qint64 settleMs);
    bool reconcileQueued() const { return !m_reconcileQueued.isEmpty(); }

    // Let the current pass land first, then hold new scans until the cleanup
    // (including cache writes) is finished. Runs the callback on this thread.
    bool importCleanup(ImportedCaptureCleanup::Request request,
                       std::function<void(const ImportedCaptureCleanup::Result&)> completed);

signals:
    void scanFinished(int added);
    void foldersReconciled(const QStringList& paths, const CaptureScanner::Delta& delta);

private:
    // What a pass looks at: a root, or one file or folder inside it.
    struct Target
    {
        QString root;
        QString path;
    };
    struct FoundCapture
    {
        QString path;
        QString key;
        QString type;
        QString game;
        QString createdAt;
        QString source;
        QString thumbnail;
    };
    struct WalkResult
    {
        QVector<FoundCapture> found;              // not in the index yet
        QVector<QPair<QString, QString>> thumbnailFixes;   // known path -> new thumbnail
        QSet<QString> seen;                       // stored key of every media file found
        QSet<QString> presentElsewhere;           // unseen rows whose file still exists
        QSet<QString> statted;                    // unseen rows checked on the worker
        bool deferred = false;                    // a file was too fresh to index
        bool cancelled = false;                   // shutdown stopped the walk
    };
    // A file that was still fresh when last walked: as long as it keeps the
    // same size and mtime, settleMs of our own elapsed time over that window
    // says the writer stopped touching it and the capture may be indexed.
    struct FreshFile
    {
        qint64 size = -1;
        QDateTime modified;
        QElapsedTimer since;
    };
    // The filesystem half of a scan: walks the targets against an index
    // snapshot and decodes thumbnails. Touches no database, so it is safe on
    // a worker thread; the settle observations it keeps are behind a lock.
    // scope as in refreshMissing(); cancel, when set, stops the walk early.
    WalkResult walk(const QVector<Target>& targets,
                           const QHash<QString, CaptureIndexEntry>& index,
                           qint64 settleMs, const QString& thumbnailsDir, ThumbnailGate& gate,
                           const QStringList& scope = {}, const std::atomic_bool* cancel = nullptr);
    static QVector<Target> wholeRoots(const QVector<Root>& roots);
    // The given paths that lie in a capture root, with that root.
    static QVector<Target> targetsFor(const QStringList& paths, const QVector<Root>& roots);
    // Each insert rechecks the live database for intervening publications.
    int apply(const WalkResult& result, const QStringList& scope, Delta& delta);
    // A walk result being written to the database, possibly over several
    // event-loop turns.
    struct ApplyJob
    {
        WalkResult result;
        QStringList scope;
        QVector<Root> walkedRoots;
        Delta delta;
        qsizetype next = 0;                         // next thumbnail fix, then capture
        bool full = false;
    };
    // Writes items until budgetMs passes (-1: all) in one transaction.
    // Returns true once every item is written.
    bool applySlice(ApplyJob& job, qint64 budgetMs);
    void continueApply(const std::shared_ptr<ApplyJob>& job);
    static constexpr qint64 kApplySliceMs = 25;
    // One background pass: a full scan (scope empty) or a reconcile of scope.
    void startPass(bool full, const QStringList& paths, qint64 settleMs);
    void finishPass(bool full, const QVector<Root>& walkedRoots, const QStringList& scope,
                    const WalkResult& result);
    void startQueuedPass();
    void startImportCleanup();
    void refreshMissing(const WalkResult& result, Delta& delta);

    CaptureDatabase* m_db;
    CaptureLocations* m_locations;
    QString m_thumbnailsDir;
    std::shared_ptr<ThumbnailGate> m_thumbnailGate;
    QThreadPool m_pool;   // one worker; the destructor waits for it
    bool m_asyncRunning = false;
    bool m_importCleanupRunning = false;
    std::function<void()> m_pendingImportCleanup;
    bool m_asyncQueued = false;               // a full scan follows the current pass
    QStringList m_reconcileQueued;            // paths for a follow-up reconcile
    qint64 m_reconcileQueuedSettleMs = 0;
    QMutex m_freshMutex;                      // guards m_fresh
    QHash<QString, FreshFile> m_fresh;        // fresh files seen by a walk
    // Set by the destructor; the worker stops at the next file instead of
    // holding shutdown for a whole library walk.
    std::shared_ptr<std::atomic_bool> m_cancel = std::make_shared<std::atomic_bool>(false);
};

Q_DECLARE_METATYPE(CaptureScanner::Delta)
