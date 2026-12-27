#pragma once

#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QVector>

#include <memory>

class QTimer;

// Tells the library when files appear, disappear or get renamed under a
// capture root, so the gallery follows Explorer deletes and Recycle Bin
// restores without a manual rescan.
//
// One Windows change notification per root, watching the whole subtree for
// name changes only. Unlike QFileSystemWatcher (a handle per directory) this
// never holds subfolders open, so the user can still delete a game folder.
// Size/timestamp writes are not watched: a clip being encoded does not wake
// the scanner. Events are debounced and reported as the paths that changed.
//
// A root that cannot be opened (offline drive) or is lost later is tried again
// in the background, less and less often, and reported as changed once it is
// back. Roots are only ever opened on a worker: an offline share can stall.
class CaptureFolderWatcher : public QObject
{
    Q_OBJECT
public:
    explicit CaptureFolderWatcher(QObject* parent = nullptr);
    ~CaptureFolderWatcher() override;

    // Re-arms the watches; unchanged roots keep theirs. New ones are opened in
    // the background and appear in roots() once they are watched.
    void setRoots(const QStringList& roots);
    QStringList roots() const;
    // Start the full scan after the initial watches are armed. A slow share
    // gets a separate reconciliation when it finally opens.
    void requestScan();

    // Reports these paths again after delayMs even without a new event.
    void recheckLater(const QStringList& paths, int delayMs);

    static constexpr int kDebounceMs = 600;
    static constexpr int kFirstRetryMs = 2000;
    static constexpr int kMaxRetryMs = 60000;
    // More separate changes than this in one root are reported as the root.
    static constexpr int kMaxPathsPerRoot = 64;

signals:
    void scanReady();
    // Files or folders that were added, removed or renamed; a root itself when
    // anything below it may have changed.
    void pathsChanged(const QStringList& paths);

private:
    struct Watch;
    struct Unwatched
    {
        QString root;
        bool opening = false;   // an attempt is running on the worker
        bool absent = false;    // an attempt failed or the watch was lost
    };

    void openUnwatched();
    void checkScanReady();
    void opened(const QString& root, const std::shared_ptr<Watch>& watch);
    void onSignalled(const std::shared_ptr<Watch>& watch);
    void flush();

    QStringList m_roots;                       // every wanted root, watched or not
    QVector<std::shared_ptr<Watch>> m_watches;
    QVector<Unwatched> m_unwatched;
    QSet<QString> m_pending;
    QSet<QString> m_recheck;
    QTimer* m_debounce = nullptr;
    QTimer* m_recheckTimer = nullptr;
    QTimer* m_retryTimer = nullptr;
    QTimer* m_scanTimer = nullptr;
    int m_retryDelayMs = kFirstRetryMs;
    QThreadPool m_pool;
};
