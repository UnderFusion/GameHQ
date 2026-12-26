#include "capture/ReplayCache.h"
#include "capture/CaptureUtil.h"
#include "capture/SegmentLease.h"
#include "games/GameDetector.h"

#include <QDir>
#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace {
bool ordinaryDirectory(const QString& path)
{
    const auto native = QDir::toNativeSeparators(path).toStdWString();
    const DWORD attr = GetFileAttributesW(native.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    return (attr & FILE_ATTRIBUTE_DIRECTORY) && !(attr & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool ordinaryFile(const QString& path)
{
    const auto native = QDir::toNativeSeparators(path).toStdWString();
    const DWORD attr = GetFileAttributesW(native.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}
}

ReplayCache::ReplayCache(QString root) : m_root(QDir::cleanPath(root)) {}

bool ReplayCache::safeProfile(const QString& path) const
{
    // Exactly replay-cache/<game>/<encoder profile>. Never descend through
    // junctions, including a junction at the cache root itself.
    static const QRegularExpression profile(QStringLiteral(
        "^(video|audio|gameaudio)-[0-9]+x[0-9]+-[0-9]+fps(-[0-9]+hz-[0-9]+ch)?(-[0-9a-f]{24})?$"));
    const QFileInfo dir(path);
    return QDir::isAbsolutePath(m_root) && QFileInfo(m_root).fileName() == QStringLiteral("replay-cache")
        && QDir::cleanPath(path) == path && QFileInfo(dir.path()).path() == m_root
        && profile.match(dir.fileName()).hasMatch()
        && ordinaryDirectory(m_root) && ordinaryDirectory(dir.path()) && ordinaryDirectory(path);
}

bool ReplayCache::activate(const QString& path, Window window, FinalizedRing* known)
{
    const bool resume = m_parked.removeIf([&](const Ring& ring) {
        if (ring.path.compare(path, Qt::CaseInsensitive) != 0)
            return false;
        if (known)
            *known = ring.segments;
        return true;
    }) != 0;
    m_active = path;
    // At most two rings globally. During a focus change the two old
    // rings stay parked until we know which window is being resumed.
    while (m_parked.size() > 1)
        cleanProfile(m_parked.takeFirst().path, true);
    if (window.hwnd)
        m_recording = Ring{path, window, {}};
    return resume;
}

void ReplayCache::deactivate(FinalizedRing segments)
{
    m_active.clear();
    if (m_recording) {
        const auto& w = m_recording->window;
        if (GameDetector::windowMatchesProcess(w.hwnd, w.pid, w.started)) {
            m_recording->segments = std::move(segments);
            m_parked.append(std::move(*m_recording));
        } else {
            cleanProfile(m_recording->path, true);
        }
        m_recording.reset();
    }
    reapClosedWindows();
}

void ReplayCache::reapClosedWindows()
{
    m_parked.removeIf([this](const Ring& ring) {
        const auto& w = ring.window;
        if (GameDetector::windowMatchesProcess(w.hwnd, w.pid, w.started))
            return false;
        cleanProfile(ring.path, true);
        return true;
    });
}

void ReplayCache::retireParked()
{
    for (const Ring& ring : std::as_const(m_parked))
        cleanProfile(ring.path, true);
    m_parked.clear();
}

void ReplayCache::cleanProfile(const QString& path, bool all)
{
    if (!safeProfile(path))
        return;
    const QDir profile(path);
    const auto files = profile.entryInfoList({QStringLiteral("*_clip.mp4")}, QDir::Files | QDir::NoSymLinks);
    const qint64 cutoff = QDateTime::currentSecsSinceEpoch() - CaptureUtil::kStaleSegmentMaxAgeSecs;
    for (const QFileInfo& file : files) {
        if (CaptureUtil::isSegmentName(file.fileName())
            && (all || file.lastModified().toSecsSinceEpoch() < cutoff))
            SegmentLease::removeWhenUnleased(file.filePath(), [root = m_root, path](const QString& segment) {
                // Deferred removal can run after the worker and its cache
                // have gone away. Recheck the directory before using the path.
                return ReplayCache(root).safeProfile(path) && ordinaryFile(segment);
            });
    }
    // Non-recursive. Leased files, unrelated files and failed removals keep
    // the directory around until a later sweep.
    if (QDir().rmdir(path))
        QDir().rmdir(QFileInfo(path).path());
}

void ReplayCache::sweep(bool urgent)
{
    SegmentLease::retryRetired();
    if (!ordinaryDirectory(m_root))
        return;
    const auto dirs = QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks;
    const auto games = QDir(m_root).entryInfoList(dirs);
    for (const QFileInfo& game : games) {
        if (!ordinaryDirectory(game.filePath()))
            continue;
        const auto profiles = QDir(game.filePath()).entryInfoList(dirs);
        for (const QFileInfo& profile : profiles) {
            const QString path = profile.filePath();
            const auto parked = std::any_of(m_parked.cbegin(), m_parked.cend(), [&](const Ring& ring) {
                return path.compare(ring.path, Qt::CaseInsensitive) == 0;
            });
            if (path.compare(m_active, Qt::CaseInsensitive) != 0 && !parked)
                cleanProfile(path, urgent);
        }
    }
}

bool ReplayCache::checkSpace(const std::function<qint64()>& available)
{
    constexpr qint64 MiB = 1024 * 1024;
    const qint64 free = available();
    if (m_paused) {
        if (free >= m_reserve + 256 * MiB)
            m_paused = false;
    } else if (free >= 0 && free < m_reserve) {
        reapClosedWindows();
        sweep(true);
        if (available() < m_reserve) {
            retireParked();
            m_paused = available() < m_reserve;
        }
    }
    return !m_paused;
}
