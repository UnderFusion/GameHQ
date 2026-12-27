#include "storage/CaptureScanner.h"
#include "core/ShutdownWait.h"
#include "core/MainThreadScope.h"
#include "storage/CaptureDatabase.h"
#include "storage/PathScope.h"
#include "storage/ThumbnailGate.h"
#include "storage/ThumbnailService.h"
#include "config/CaptureLocations.h"
#include "config/Paths.h"
#include "core/GameIdentity.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QMutexLocker>
#include <QTimer>
#include <QDebug>
#include <QElapsedTimer>

#include <algorithm>
#include <utility>

namespace
{
const QStringList kImageSuffixes = { "png", "jpg", "jpeg", "bmp", "webp" };
const QStringList kVideoSuffixes = { "mp4", "mkv", "mov", "avi", "webm" };

QString typeForSuffix(const QString& suffix)
{
    if (kImageSuffixes.contains(suffix))
        return QStringLiteral("screenshot");
    if (kVideoSuffixes.contains(suffix))
        return QStringLiteral("video");
    return {};
}

// A capture still being written ("clip.mp4.part"); its rename is what counts.
bool isUnfinishedCapture(const QString& path)
{
    return path.endsWith(QLatin1String(".part"), Qt::CaseInsensitive)
        && !typeForSuffix(QFileInfo(path.chopped(5)).suffix().toLower()).isEmpty();
}

// A walk from the root skips hidden folders and linked ones, so a path reported
// from inside one ($RECYCLE.BIN on a watched drive) is none of the library's.
bool reachableFrom(const QString& root, const QString& path)
{
    for (QString at = path; at.size() > root.size(); at = QFileInfo(at).path()) {
        const QFileInfo info(at);
        if (info.isHidden() || (info.isSymLink() && info.isDir()))
            return false;
    }
    return true;
}
} // namespace

CaptureScanner::CaptureScanner(CaptureDatabase* db, CaptureLocations* locations,
                               QString thumbnailsDir, QObject* parent)
    : QObject(parent)
    , m_db(db)
    , m_locations(locations)
    , m_thumbnailsDir(std::move(thumbnailsDir))
    , m_thumbnailGate(std::make_shared<ThumbnailGate>())
{
    m_pool.setMaxThreadCount(1);
    m_pool.setObjectName(QStringLiteral("GameHQ library scan"));
}

CaptureScanner::~CaptureScanner()
{
    // The worker posts its result to this object; finish it before going.
    // Cancelled first, so the wait is one file's work, not a whole library.
    m_cancel->store(true);
    ShutdownWait::untilDone("library scan", [this](int ms) { return m_pool.waitForDone(ms); });
}

namespace
{
bool underAnyRoot(const QString& storedKey, const QStringList& scope)
{
    if (scope.isEmpty())
        return true;
    const QString resolved = QDir::cleanPath(Paths::fromStoredPath(storedKey));
    return std::any_of(scope.cbegin(), scope.cend(), [&](const QString& root) {
        return PathScope::contains(root, resolved);
    });
}

bool sameRoots(const QVector<CaptureScanner::Root>& a, const QVector<CaptureScanner::Root>& b)
{
    if (a.size() != b.size())
        return false;
    for (qsizetype i = 0; i < a.size(); ++i) {
        if (a[i].source != b[i].source || a[i].path.compare(b[i].path, Qt::CaseInsensitive) != 0)
            return false;
    }
    return true;
}
} // namespace

QVector<CaptureScanner::Root> CaptureScanner::roots() const
{
    QVector<Root> out;
    QStringList seen;
    const auto add = [&](const QString& path, const QString& source) {
        if (path.trimmed().isEmpty())
            return;
        const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(path));
        if (seen.contains(clean, Qt::CaseInsensitive))
            return;
        seen.append(clean);
        out.append({ clean, source });
    };
    if (m_locations) {
        for (const QString& root : m_locations->managedRoots())
            add(root, QStringLiteral("GameHQ"));
    }
    for (const QString& folder : m_db->watchedFolders())
        add(folder, QStringLiteral("Imported"));
    return out;
}

QVector<CaptureScanner::Target> CaptureScanner::wholeRoots(const QVector<Root>& roots)
{
    QVector<Target> targets;
    for (const Root& root : roots)
        targets.append({ root.path, root.path });
    return targets;
}

QVector<CaptureScanner::Target> CaptureScanner::targetsFor(const QStringList& paths,
                                                           const QVector<Root>& roots)
{
    QVector<Target> targets;
    for (const QString& path : paths) {
        if (isUnfinishedCapture(path))
            continue;
        // Same precedence as a full scan: the first root holding it names it.
        for (const Root& root : roots) {
            if (!PathScope::contains(root.path, path))
                continue;
            const bool whole = path.size() == root.path.size();
            targets.append({ root.path, whole ? root.path : path });
            break;
        }
    }
    return targets;
}

int CaptureScanner::scanAll()
{
    if (m_importCleanupRunning || m_pendingImportCleanup) {
        scanAllAsync();
        return 0;
    }
    // One snapshot of the captures table up front; the walk below then diffs
    // against memory instead of issuing two queries per file on disk.
    const WalkResult result = walk(wholeRoots(roots()), m_db->captureIndex(), 0,
                                   m_thumbnailsDir, *m_thumbnailGate);
    Delta delta;
    apply(result, {}, delta);
    qInfo() << "Scan: finished," << delta.added << "new capture(s),"
            << m_db->missingCaptureKeys().size() << "missing on disk";
    emit scanFinished(delta.added);
    return delta.added;
}

void CaptureScanner::scanAllAsync()
{
    if (m_asyncRunning || m_importCleanupRunning || m_pendingImportCleanup) {
        m_asyncQueued = true;
        return;
    }
    startPass(true, {}, 0);
}

void CaptureScanner::reconcileAsync(const QStringList& paths, qint64 settleMs)
{
    if (paths.isEmpty())
        return;
    if (m_asyncRunning || m_importCleanupRunning || m_pendingImportCleanup) {
        // Bounded: one merged path set, never a queue of passes.
        for (const QString& path : paths) {
            if (!m_reconcileQueued.contains(path, Qt::CaseInsensitive))
                m_reconcileQueued.append(path);
        }
        m_reconcileQueuedSettleMs = qMax(m_reconcileQueuedSettleMs, settleMs);
        return;
    }
    startPass(false, paths, settleMs);
}

void CaptureScanner::startPass(bool full, const QStringList& paths, qint64 settleMs)
{
    const QVector<Root> current = roots();
    const QVector<Target> targets = full ? wholeRoots(current) : targetsFor(paths, current);
    QStringList scope;
    if (!full) {
        for (const Target& target : targets)
            scope.append(target.path);
        if (scope.isEmpty()) {
            // None of them is in a capture root any more: nothing to reconcile.
            emit foldersReconciled(paths, Delta{});
            startQueuedPass();
            return;
        }
    }
    m_asyncRunning = true;
    // Immutable inputs for the worker; the database stays on this thread.
    const QHash<QString, CaptureIndexEntry> index = m_db->captureIndex();
    const QString thumbnailsDir = m_thumbnailsDir;
    const std::shared_ptr<ThumbnailGate> gate = m_thumbnailGate;
    const std::shared_ptr<std::atomic_bool> cancel = m_cancel;
    m_pool.start([this, full, current, targets, scope, index, settleMs, thumbnailsDir, gate, cancel] {
        const WalkResult result = walk(targets, index, settleMs, thumbnailsDir, *gate, scope,
                                       cancel.get());
        if (result.cancelled)
            return;
        // Queued onto this object's thread; dropped if it is gone by then.
        QMetaObject::invokeMethod(
            this, [this, full, current, scope, result] { finishPass(full, current, scope, result); },
            Qt::QueuedConnection);
    });
}

void CaptureScanner::finishPass(bool full, const QVector<Root>& walkedRoots,
                                const QStringList& scope, const WalkResult& result)
{
    auto job = std::make_shared<ApplyJob>();
    job->full = full;
    job->walkedRoots = walkedRoots;
    job->scope = scope;
    job->result = result;
    job->delta.deferred = result.deferred;
    continueApply(job);
}

// The database half of a background pass, in slices of kApplySliceMs so a
// folder of thousands of new files never holds the GUI thread for long.
void CaptureScanner::continueApply(const std::shared_ptr<ApplyJob>& job)
{
    const MainThreadScope scope("library scan results");
    if (!sameRoots(job->walkedRoots, roots())) {
        // A folder was added, removed or retyped while this pass ran: what is
        // left of it describes a configuration that is gone.
        qInfo() << "Scan: capture roots changed during a background pass; rescanning";
        m_asyncRunning = false;
        m_asyncQueued = true;
        startQueuedPass();
        return;
    }
    if (!applySlice(*job, kApplySliceMs)) {
        QTimer::singleShot(0, this, [this, job] { continueApply(job); });
        return;
    }
    Delta& delta = job->delta;
    refreshMissing(job->result, delta);
    m_asyncRunning = false;
    if (job->full) {
        qInfo() << "Scan: finished in the background," << delta.added << "new capture(s),"
                << m_db->missingCaptureKeys().size() << "missing on disk";
        emit scanFinished(delta.added);
    } else {
        if (delta.changed()) {
            qInfo() << "Scan: folder change," << delta.added << "added," << delta.hidden
                    << "missing," << delta.restored << "back on disk";
        }
        emit foldersReconciled(job->scope, delta);
    }
    startQueuedPass();
}

void CaptureScanner::startQueuedPass()
{
    if (m_asyncRunning || m_importCleanupRunning)
        return;   // a slot connected to our signals already started one
    if (m_pendingImportCleanup) {
        startImportCleanup();
        return;
    }
    if (m_asyncQueued) {
        // A full pass covers every root, so queued folder changes ride along.
        m_asyncQueued = false;
        m_reconcileQueued.clear();
        m_reconcileQueuedSettleMs = 0;
        startPass(true, {}, 0);
        return;
    }
    if (!m_reconcileQueued.isEmpty()) {
        const QStringList paths = std::exchange(m_reconcileQueued, {});
        const qint64 settleMs = std::exchange(m_reconcileQueuedSettleMs, 0);
        startPass(false, paths, settleMs);
    }
}

bool CaptureScanner::importCleanup(
    ImportedCaptureCleanup::Request request,
    std::function<void(const ImportedCaptureCleanup::Result&)> completed)
{
    if (m_importCleanupRunning || m_pendingImportCleanup)
        return false;
    const QString database = m_db->filePath();
    const QString cache = m_thumbnailsDir;
    const QStringList managed = m_locations ? m_locations->managedRoots() : QStringList{};
    const auto cancel = m_cancel;
    m_pendingImportCleanup = [this, database, cache, managed, request = std::move(request),
                              completed = std::move(completed), cancel] {
        m_pool.start([this, database, cache, managed, request, completed, cancel] {
            const auto result = ImportedCaptureCleanup::run(database, managed, cache, request, *cancel);
            if (cancel->load())
                return;
            QMetaObject::invokeMethod(this, [this, completed, result] {
                m_importCleanupRunning = false;
                completed(result);
                startQueuedPass();
            }, Qt::QueuedConnection);
        });
    };
    startQueuedPass();
    return true;
}

void CaptureScanner::startImportCleanup()
{
    m_importCleanupRunning = true;
    auto work = std::exchange(m_pendingImportCleanup, {});
    work();
}

CaptureScanner::Delta CaptureScanner::reconcile(const QStringList& paths, qint64 settleMs)
{
    Delta delta;
    if (m_importCleanupRunning || m_pendingImportCleanup) {
        reconcileAsync(paths, settleMs);
        return delta;
    }
    const QVector<Target> targets = targetsFor(paths, roots());
    QStringList scope;
    for (const Target& target : targets)
        scope.append(target.path);
    if (scope.isEmpty())
        return delta;
    const WalkResult result = walk(targets, m_db->captureIndex(), settleMs, m_thumbnailsDir,
                                   *m_thumbnailGate, scope);
    delta.deferred = result.deferred;
    apply(result, scope, delta);
    if (delta.changed()) {
        qInfo() << "Scan: folder change," << delta.added << "added," << delta.hidden
                << "missing," << delta.restored << "back on disk";
    }
    return delta;
}

void CaptureScanner::refreshMissing(const WalkResult& result, Delta& delta)
{
    // Only the worker's scoped observations carry evidence. A row inserted
    // while the walk was running must not be hidden by that older snapshot.
    const QSet<QString> wasMissing = m_db->missingCaptureKeys();
    QStringList nowMissing;
    QStringList nowPresent;
    for (const auto& key : result.statted)
        if (!result.presentElsewhere.contains(key) && !wasMissing.contains(key))
            nowMissing.append(key);
    for (const auto& key : wasMissing)
        if (result.seen.contains(key) || result.presentElsewhere.contains(key))
            nowPresent.append(key);
    delta.hidden += m_db->setCapturesMissing(nowMissing, true);
    delta.restored += m_db->setCapturesMissing(nowPresent, false);
}

CaptureScanner::WalkResult CaptureScanner::walk(const QVector<Target>& targets,
                                                const QHash<QString, CaptureIndexEntry>& index,
                                                qint64 settleMs, const QString& thumbnailsDir,
                                                ThumbnailGate& gate, const QStringList& scope,
                                                const std::atomic_bool* cancel)
{
    WalkResult result;
    const auto cancelled = [&] {
        if (cancel && cancel->load()) {
            result.cancelled = true;
            return true;
        }
        return false;
    };
    const auto makeThumbnail = [&](const QString& path, const QString& type) {
        return gate.runOnce(path, type, [&] {
            return ThumbnailService::ensureThumbnail(path, type, thumbnailsDir);
        });
    };
    const auto repairThumbnail = [&](const QString& path, const QString& type) {
        const QString thumb = makeThumbnail(path, type);
        if (!thumb.isEmpty())
            result.thumbnailFixes.append({ path, thumb });
    };
    // Windows ignores letter case, so a folder renamed from Foo to foo holds
    // the captures already listed under Foo. Built once a path is not known in
    // its exact spelling; a live row wins over a tombstone.
    QHash<QString, QString> keyByFoldedPath;
    const auto findKnown = [&](const QString& key) {
        const auto exact = index.constFind(key);
        if (exact != index.constEnd())
            return exact;
        if (keyByFoldedPath.isEmpty()) {
            keyByFoldedPath.reserve(index.size());
            for (auto it = index.cbegin(); it != index.cend(); ++it) {
                QString& entry = keyByFoldedPath[it.key().toCaseFolded()];
                if (entry.isNull() || !it->deleted)
                    entry = it.key();
            }
        }
        const auto folded = keyByFoldedPath.constFind(key.toCaseFolded());
        return folded != keyByFoldedPath.cend() ? index.constFind(*folded) : index.constEnd();
    };
    QSet<QString> foundKeys;   // a path reachable from two roots is found once
    const QDateTime settledBefore = QDateTime::currentDateTimeUtc().addMSecs(-settleMs);
    // Forget observations of files that stopped showing up (deleted, or their
    // folder is no longer watched) well after any settle window has ended.
    // A file still being written restarts its own window, so it outlives this.
    {
        const qint64 forgetMs = qMax<qint64>(settleMs, 60000) * 2;
        QMutexLocker lock(&m_freshMutex);
        for (auto it = m_fresh.begin(); it != m_fresh.end();) {
            if (it->since.elapsed() >= forgetMs)
                it = m_fresh.erase(it);
            else
                ++it;
        }
    }
    const auto visit = [&](const QString& rootPath, const QString& path) {
        const QFileInfo info(path);
        const QString type = typeForSuffix(info.suffix().toLower());
        if (type.isEmpty())
            return;

        const QString key = CaptureDatabase::storedPathKey(path);
        const auto known = findKnown(key);
        if (known != index.constEnd()) {
            result.seen.insert(known.key());
            // The row keeps its spelling, and its thumbnail is named after it.
            const QString listed = known.key() == key ? path : Paths::fromStoredPath(known.key());
            if (!known->deleted
                && !ThumbnailService::isCurrentThumbnail(known->thumbnailPath, listed, type))
                repairThumbnail(listed, type);
            return;
        }
        if (foundKeys.contains(key.toCaseFolded()))
            return;

        const QDateTime modified = info.lastModified().toUTC();
        if (settleMs > 0 && modified > settledBefore) {
            // Age alone is no deadline: the writing machine's clock can run
            // ahead of ours, and a clock that moved back would keep the file
            // ahead of the window for as long as it stayed there. Keep the
            // writer's first turn, then index the capture once its size and
            // mtime have stayed the same for settleMs of our elapsed time.
            // A duplicate notification changes neither and keeps the first
            // sighting, so it cannot restart the wait.
            const qint64 size = info.size();
            bool stable = false;
            {
                QMutexLocker lock(&m_freshMutex);
                auto seen = m_fresh.find(key);
                if (seen == m_fresh.end() || seen->size != size
                    || seen->modified != modified) {
                    FreshFile entry;
                    entry.size = size;
                    entry.modified = modified;
                    entry.since.start();
                    m_fresh.insert(key, entry);
                } else if (seen->since.elapsed() >= settleMs) {
                    m_fresh.erase(seen);
                    stable = true;
                }
            }
            if (!stable) {
                result.deferred = true;
                return;
            }
        } else {
            QMutexLocker lock(&m_freshMutex);
            m_fresh.remove(key);
        }

        FoundCapture capture;
        capture.path = path;
        capture.key = key;
        capture.type = type;
        capture.game = GameIdentity::inferFromPath(rootPath, path);
        capture.createdAt =
            info.birthTime().isValid() ? info.birthTime().toUTC().toString(Qt::ISODate)
                                       : info.lastModified().toUTC().toString(Qt::ISODate);
        // Location alone is not evidence that GameHQ produced this file.
        capture.source = QStringLiteral("Imported");
        capture.thumbnail = makeThumbnail(path, type);
        foundKeys.insert(key.toCaseFolded());
        result.found.append(capture);
    };
    QStringList touchedRoots;
    for (const Target& target : targets) {
        if (target.root.isEmpty())
            continue;
        const QFileInfo info(target.path);
        if (!info.exists() || !reachableFrom(target.root, target.path))
            continue;
        if (!touchedRoots.contains(target.root))
            touchedRoots.append(target.root);
        if (!info.isDir()) {
            if (cancelled())
                return result;
            visit(target.root, target.path);
            continue;
        }
        QDirIterator it(target.path, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            if (cancelled())
                return result;
            visit(target.root, QDir::cleanPath(it.next()));
        }
    }
    // The existence checks refreshMissing() needs for rows the walk did not
    // see; an offline drive can stall each one, so not on the caller's thread.
    for (auto it = index.cbegin(); it != index.cend(); ++it) {
        if (it->deleted || result.seen.contains(it.key()))
            continue;
        if (!underAnyRoot(it.key(), scope)) {
            // Outside the changed paths, but writes are not reported: a clip
            // another recorder has finished meanwhile gets its preview here.
            if (it->thumbnailPath.isEmpty() && !touchedRoots.isEmpty()
                && underAnyRoot(it.key(), touchedRoots)) {
                if (cancelled())
                    return result;
                const QString path = Paths::fromStoredPath(it.key());
                const QString type = typeForSuffix(QFileInfo(path).suffix().toLower());
                if (!type.isEmpty() && QFileInfo::exists(path))
                    repairThumbnail(path, type);
            }
            continue;
        }
        if (cancelled())
            return result;
        result.statted.insert(it.key());
        if (QFileInfo::exists(Paths::repairMovedPath(it.key())))
            result.presentElsewhere.insert(it.key());
    }
    return result;
}

bool CaptureScanner::applySlice(ApplyJob& job, qint64 budgetMs)
{
    const qsizetype fixes = job.result.thumbnailFixes.size();
    const qsizetype total = fixes + job.result.found.size();
    if (job.next >= total)
        return true;
    QElapsedTimer timer;
    timer.start();
    qsizetype next = job.next;
    int added = 0;
    bool ok = m_db->beginWriteBatch();
    if (ok) {
        while (ok && next < total) {
            const qsizetype i = next++;
            if (i < fixes) {
                const auto& fix = job.result.thumbnailFixes.at(i);
                ok = m_db->setThumbnailForCapture(fix.first, fix.second);
            } else {
                const FoundCapture& capture = job.result.found.at(i - fixes);
                const int id = m_db->insertCapture(capture.path, capture.type, capture.game,
                                                   capture.createdAt, capture.source);
                if (id < 0)
                    ok = m_db->hasCapture(capture.path); // simultaneous publish or tombstone
                else {
                    ok = capture.thumbnail.isEmpty() || m_db->setThumbnail(id, capture.thumbnail);
                    ++added;
                }
            }
            if (budgetMs >= 0 && timer.elapsed() >= budgetMs)
                break;
        }
        if (ok)
            ok = m_db->commitWriteBatch();
        else
            m_db->rollbackWriteBatch();
    }
    if (!ok) {
        qWarning() << "Scan: batch failed, leaving uncommitted files for the next scan";
        job.delta.failed = true;
        return true;
    }
    for (qsizetype i = job.next; i < qMin(next, fixes); ++i)
        job.delta.repaired.append(job.result.thumbnailFixes.at(i).first);
    job.next = next;
    job.delta.added += added;
    return next >= total;
}

int CaptureScanner::apply(const WalkResult& result, const QStringList& scope, Delta& delta)
{
    ApplyJob job;
    job.result = result;
    job.scope = scope;
    applySlice(job, -1);
    delta.added += job.delta.added;
    delta.failed = job.delta.failed;
    delta.repaired = job.delta.repaired;
    refreshMissing(result, delta);
    return job.delta.added;
}
