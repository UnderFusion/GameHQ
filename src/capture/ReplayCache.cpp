#include "capture/ReplayCache.h"
#include "capture/CaptureUtil.h"
#include "capture/SegmentLease.h"
#include "games/GameDetector.h"

#include <QDir>
#include <QRegularExpression>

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

bool ReplayCache::activate(const QString& path, Window window)
{
    const QString key = path.toCaseFolded();
    const bool resume = m_parked.contains(key);
    m_active = key;
    if (window.hwnd)
        m_parked.insert(key, Ring{path, window});
    return resume;
}

void ReplayCache::deactivate()
{
    m_active.clear();
    reapClosedWindows();
}

void ReplayCache::reapClosedWindows()
{
    for (auto it = m_parked.begin(); it != m_parked.end();) {
        const Window& w = it->window;
        if (it.key() == m_active || GameDetector::windowMatchesProcess(w.hwnd, w.pid, w.started)) {
            ++it;
            continue;
        }
        cleanProfile(it->path, true);
        it = m_parked.erase(it);
    }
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
            SegmentLease::removeWhenUnleased(file.filePath());
    }
    // Non-recursive. Leased files, unrelated files and failed removals keep
    // the directory around until a later sweep.
    if (QDir().rmdir(path))
        QDir().rmdir(QFileInfo(path).path());
}

void ReplayCache::sweep(bool urgent)
{
    if (!ordinaryDirectory(m_root))
        return;
    const auto dirs = QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks;
    const auto games = QDir(m_root).entryInfoList(dirs);
    for (const QFileInfo& game : games) {
        if (!ordinaryDirectory(game.filePath()))
            continue;
        const auto profiles = QDir(game.filePath()).entryInfoList(dirs);
        for (const QFileInfo& profile : profiles) {
            const QString key = profile.filePath().toCaseFolded();
            if (key != m_active && !m_parked.contains(key))
                cleanProfile(profile.filePath(), urgent);
        }
    }
}

bool ReplayCache::checkSpace(const std::function<qint64()>& available)
{
    constexpr qint64 MiB = 1024 * 1024;
    const qint64 free = available();
    if (m_paused) {
        if (free >= 768 * MiB)
            m_paused = false;
    } else if (free >= 0 && free < 512 * MiB) {
        reapClosedWindows();
        sweep(true);
        m_paused = available() < 512 * MiB;
    }
    return !m_paused;
}
