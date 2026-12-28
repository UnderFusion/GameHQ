#include "capture/SegmentRing.h"
#include "capture/CaptureUtil.h"
#include "capture/ReplayExporter.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QSet>

#include <utility>

void SegmentRing::start(const QString& cacheDir, int keepSegments, int segmentSeconds)
{
    m_cacheDir = cacheDir;
    m_keepSegments = keepSegments;
    m_segmentSeconds = segmentSeconds;
    m_segments.clear();
    m_finalizedSizes.clear();
    m_shortDurations.clear();
    m_lastClosedMediaPath.clear();
}

FinalizedRing SegmentRing::finalized() const
{
    FinalizedRing ring;
    for (const QString& path : m_segments) {
        const QFileInfo info(path);
        const qint64 size = m_finalizedSizes.value(path, -1);
        if (size > 0 && info.size() == size)
            ring.append({path, size, info.lastModified().toMSecsSinceEpoch(), m_shortDurations.value(path)});
    }
    return ring;
}

// Session-only footage never comes from a directory listing: other windows may
// use the same folder. Only what the previous recorder handed over counts.
void SegmentRing::adopt(const FinalizedRing& known)
{
    for (const FinalizedSegment& segment : known) {
        const QFileInfo info(segment.path);
        if (!info.isFile() || info.size() != segment.size || SegmentLease::isRetired(segment.path)
            || info.lastModified().toMSecsSinceEpoch() != segment.modifiedMs)
            continue;
        m_segments.append(segment.path);
        m_finalizedSizes.insert(segment.path, segment.size);
        if (segment.duration100ns > 0)
            m_shortDurations.insert(segment.path, segment.duration100ns);
    }
    trim();
    if (!m_segments.isEmpty())
        qInfo().noquote() << QStringLiteral("SegmentRecorder: kept %1 segments of the same window")
                                 .arg(m_segments.size());
}

void SegmentRing::restore(const FinalizedRing& known, StaleFiles stale)
{
    m_segments.clear();
    m_finalizedSizes.clear();
    m_shortDurations.clear();
    QHash<QString, FinalizedSegment> finalized;
    for (const FinalizedSegment& segment : known)
        finalized.insert(QFileInfo(segment.path).fileName(), segment);
    int opened = 0;
    // Restore the ring from any segments left on disk by a previous session/arm.
    // Without this, every teardown (alt-tab/overlay flicker disarming the buffer)
    // wipes the in-memory m_segments list, so a save right after re-arm yields
    // only the 1-2 s recorded since the re-arm instead of the configured window.
    // Filenames are timestamped "yyyy-MM-dd_HH-mm-ss-zzz_clip.mp4" => lexical
    // sort is chronological.
    //
    // STALE THRESHOLD: must be MUCH wider than the configured replay length. The
    // buffer disarms whenever the game loses foreground focus (alt-tab, overlay,
    // UAC, a loading screen) and re-arms seconds-to-minutes later. The segment
    // files' mtimes are the moment each was FINALISED, so by the time we re-arm,
    // even a healthy 30 s ring is already 30-60 s old. A threshold of just
    // `lengthSeconds` (e.g. 30 s) therefore deletes the entire ring on almost
    // every re-arm — leaving "restored 1/6" and the user getting a ~5 s clip
    // instead of the configured 30 s. 10 minutes is generous enough to survive
    // any normal focus churn while still clearing genuinely orphaned files from
    // a previous play session; the ring trim below enforces the segment cap.
    {
        const qint64 lengthSecs = qint64(m_keepSegments) * m_segmentSeconds;
        const qint64 staleSecs  = CaptureUtil::kStaleSegmentMaxAgeSecs;   // 10 min — see note above
        const qint64 nowSecs    = QDateTime::currentSecsSinceEpoch();
        QFileInfoList files = QDir(m_cacheDir).entryInfoList(
            QStringList() << QStringLiteral("*_clip.mp4"), QDir::Files | QDir::NoSymLinks, QDir::Name);
        files.removeIf([](const QFileInfo& file) { return !CaptureUtil::isSegmentName(file.fileName()); });
        // Probing opens the file through Media Foundation, and it is the whole
        // cost of a restore. Short segments handed back by a live recorder
        // can extend the file count without extending the time window.
        // The margin absorbs segments the probe itself has to reject.
        const qsizetype probeWindow = qMax(qsizetype(qMax(1, m_keepSegments)), known.size()) + 2;
        const qsizetype firstProbe  = qMax(qsizetype(0), files.size() - probeWindow);
        for (qsizetype index = 0; index < files.size(); ++index) {
            const QFileInfo& file = files.at(index);
            const QString full = m_cacheDir + QLatin1Char('/') + file.fileName();
            // An evicted ring may still physically exist during its export.
            // It must not rejoin a replacement ring and disappear mid-save.
            if (SegmentLease::isRetired(full))
                continue;
            // A segment an in-flight export still leases is never deleted and
            // keeps its place in the ring like any restored segment.
            if (index < firstProbe && SegmentLease::pruneForRestore(full))
                continue;
            const qint64 ageSecs = nowSecs - file.lastModified().toSecsSinceEpoch();
            if (stale == StaleFiles::Remove
                && ageSecs > staleSecs && SegmentLease::pruneForRestore(full))
                continue;
            // This process finalized the file and nothing touched it since.
            const FinalizedSegment same = finalized.value(file.fileName());
            if (same.size > 0 && same.size == file.size()
                && same.modifiedMs == file.lastModified().toMSecsSinceEpoch()) {
                m_segments.append(full);
                m_finalizedSizes.insert(full, same.size);
                if (same.duration100ns > 0)
                    m_shortDurations.insert(full, same.duration100ns);
                continue;
            }
            // A crash can leave an empty or truncated segment (the prepared
            // writer's file, a segment cut mid-write). The exporter refuses
            // any bad input, so admitting one would fail every save until the
            // ring rolled past it. Only segments with real video rejoin.
            // The recorder already holds its MF ref, so the probe must
            // not start/stop MF or COM itself (issue #39).
            const auto probe = m_segmentProbe ? m_segmentProbe
                                              : &ReplayExporter::hasReadableVideoStarted;
            ++opened;
            if (!probe(full)) {
                qWarning().noquote() << QStringLiteral(
                    "SegmentRecorder: not restoring unreadable segment %1 (bytes=%2)")
                    .arg(full).arg(QFileInfo(full).size());
                SegmentLease::removeIfUnleased(full);
                continue;
            }
            m_segments.append(full);
            m_finalizedSizes.insert(full, QFileInfo(full).size());
        }
        // entryList already sorted chronologically; trim oldest if over capacity.
        trim();
        if (!m_segments.isEmpty())
            qInfo().noquote() << QStringLiteral(
                "SegmentRecorder: restored %1/%2 segments from disk (window=%3s, %4 opened to check)")
                .arg(m_segments.size()).arg(m_keepSegments).arg(lengthSecs).arg(opened);
    }
}

void SegmentRing::append(const QString& path, qint64 duration100ns)
{
    add(path, duration100ns, QFileInfo(path).size());
    trim();
}

void SegmentRing::add(const QString& path, qint64 duration100ns, qint64 bytes)
{
    m_segments.append(path);
    m_finalizedSizes.insert(path, bytes);
    if (duration100ns > 0 && duration100ns < qint64(m_segmentSeconds) * 10000000)
        m_shortDurations.insert(path, duration100ns);
    m_lastClosedMediaPath = path;
}

QStringList SegmentRing::expired() const
{
    return m_segments.first(m_segments.size() - windowCount());
}

void SegmentRing::forget(const QStringList& removed)
{
    if (removed.isEmpty())
        return;
    m_segments.removeIf([&removed](const QString& path) { return removed.contains(path); });
    dropDetailsOfGoneSegments();
}

int SegmentRing::windowCount() const
{
    if (m_shortDurations.isEmpty())
        return int(qMin(qsizetype(m_keepSegments), m_segments.size()));
    // A save closes a partial segment. Count only its recorded time, and
    // never add an older whole file that would exceed the replay window.
    const qint64 nominal = qint64(m_segmentSeconds) * 10000000;
    qint64 remaining = nominal * m_keepSegments;
    int count = 0;
    for (auto it = m_segments.crbegin(); it != m_segments.crend(); ++it) {
        const qint64 duration = m_shortDurations.value(*it, nominal);
        if (duration > remaining)
            break;
        remaining -= duration;
        ++count;
    }
    return count;
}

void SegmentRing::trim()
{
    const auto count = m_segments.size();
    SegmentLease::trim(m_segments, windowCount());
    if (m_segments.size() != count)
        dropDetailsOfGoneSegments();
}

void SegmentRing::dropDetailsOfGoneSegments()
{
    const QSet<QString> kept(m_segments.cbegin(), m_segments.cend());
    m_finalizedSizes.removeIf([&kept](QHash<QString, qint64>::iterator item) {
        return !kept.contains(item.key());
    });
    m_shortDurations.removeIf([&kept](QHash<QString, qint64>::iterator item) {
        return !kept.contains(item.key());
    });
}

void SegmentRing::removeAll()
{
    for (const QString& path : std::as_const(m_segments))
        SegmentLease::removeWhenUnleased(path);
    m_segments.clear();
    m_finalizedSizes.clear();
    m_shortDurations.clear();
}

SegmentLease SegmentRing::lease() const
{
    // Older leased files can remain in m_segments, but are not part of a new save.
    return SegmentLease(m_segments.last(windowCount()), m_finalizedSizes);
}

bool SegmentRing::hasClosedMedia() const
{
    // A leased file older than the normal replay window is not in a new save.
    const qsizetype index = m_segments.lastIndexOf(m_lastClosedMediaPath);
    return index >= m_segments.size() - windowCount();
}
