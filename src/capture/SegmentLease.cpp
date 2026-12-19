#include "capture/SegmentLease.h"
#include "core/MediaIdentity.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>

namespace {
struct Registry {
    struct RetiredFile {
        QString path;
        std::function<bool(const QString&)> canRemove;
        QString identity = MediaIdentity::snapshot(path);

        bool remove() const {
            if (!QFile::exists(path))
                return true;
            if (canRemove && !canRemove(path))
                return false;
            const auto current = MediaIdentity::snapshot(path);
            if (current.isEmpty() || identity.isEmpty())
                return false;
            // Another writer may already have reused this path. Its file
            // has no relationship to the previous retirement obligation.
            return current != identity || QFile::remove(path);
        }
    };
    QMutex mutex;
    QHash<QString, int> references;
    QHash<QString, RetiredFile> retiredPaths;
    quint64 nextOwner = 0;

    // Caller holds mutex. Keep both the marker and the safety check on failure.
    void retry(const QString& key) {
        auto it = retiredPaths.find(key);
        if (it != retiredPaths.end() && !references.contains(key) && it->remove())
            retiredPaths.erase(it);
    }
};

Registry& registry()
{
    static Registry value;
    return value;
}

QString pathKey(const QString& path)
{
    QString key = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
#ifdef Q_OS_WIN
    key = key.toCaseFolded();
#endif
    return key;
}
}

struct SegmentLease::State {
    QStringList paths;
    QStringList keys;
    QList<qint64> finalizedSizes;
    quint64 owner = 0;

    ~State()
    {
        auto& r = registry();
        QMutexLocker lock(&r.mutex);
        for (const QString& key : keys) {
            auto it = r.references.find(key);
            if (--it.value() == 0) {
                r.references.erase(it);
                r.retry(key);
            }
        }
    }
};

SegmentLease::SegmentLease() = default;
SegmentLease::~SegmentLease() = default;
SegmentLease::SegmentLease(SegmentLease&&) noexcept = default;
SegmentLease& SegmentLease::operator=(SegmentLease&&) noexcept = default;

SegmentLease::SegmentLease(QStringList paths, const QHash<QString, qint64>& finalizedSizes)
    : m_state(std::make_unique<State>())
{
    m_state->paths = std::move(paths);
    auto& r = registry();
    QMutexLocker lock(&r.mutex);
    m_state->owner = ++r.nextOwner;
    for (const QString& path : m_state->paths) {
        const QString key = pathKey(path);
        m_state->keys.append(key);
        const auto recorded = finalizedSizes.constFind(path);
        m_state->finalizedSizes.append(recorded == finalizedSizes.cend() ? QFileInfo(path).size() : *recorded);
        ++r.references[key];
    }
}

const QStringList& SegmentLease::paths() const
{
    static const QStringList empty;
    return m_state ? m_state->paths : empty;
}

quint64 SegmentLease::ownerId() const
{
    return m_state ? m_state->owner : 0;
}

bool SegmentLease::filesMatchFinalizedSizes() const
{
    if (isEmpty())
        return false;
    for (qsizetype i = 0; i < m_state->paths.size(); ++i) {
        const QFileInfo info(m_state->paths.at(i));
        const qint64 size = m_state->finalizedSizes.at(i);
        if (size <= 0 || !info.isFile() || info.size() != size)
            return false;
    }
    return true;
}

bool SegmentLease::removeIfUnleased(const QString& path)
{
    auto& r = registry();
    QMutexLocker lock(&r.mutex);
    const auto key = pathKey(path);
    if (r.references.contains(key))
        return false;
    if (r.retiredPaths.contains(key)) {
        r.retry(key);
        return !r.retiredPaths.contains(key);
    }
    return QFile::remove(path) || !QFile::exists(path);
}

bool SegmentLease::isRetired(const QString& path)
{
    auto& r = registry();
    QMutexLocker lock(&r.mutex);
    return r.retiredPaths.contains(pathKey(path));
}

void SegmentLease::retryRetired()
{
    auto& r = registry();
    QMutexLocker lock(&r.mutex);
    const auto keys = r.retiredPaths.keys();
    for (const auto& key : keys)
        r.retry(key);
}

bool SegmentLease::pruneForRestore(const QString& path)
{
    auto& r = registry();
    QMutexLocker lock(&r.mutex);
    const auto key = pathKey(path);
    if (r.references.contains(key))
        return false;
    if (!r.retiredPaths.contains(key))
        r.retiredPaths.insert(key, Registry::RetiredFile{path, {}});
    r.retry(key);
    return true;
}

void SegmentLease::removeWhenUnleased(const QString& path,
                                      std::function<bool(const QString&)> canRemove)
{
    auto& r = registry();
    QMutexLocker lock(&r.mutex);
    const QString key = pathKey(path);
    auto previous = r.retiredPaths.find(key);
    if (previous == r.retiredPaths.end())
        r.retiredPaths.insert(key, Registry::RetiredFile{path, std::move(canRemove)});
    else if (canRemove)
        previous->canRemove = std::move(canRemove);
    r.retry(key);
}

void SegmentLease::trim(QStringList& paths, int keep)
{
    const qsizetype cutoff = paths.size() - qMax(0, keep);
    for (qsizetype i = cutoff; i > 0; --i) {
        if (removeIfUnleased(paths.at(i - 1)))
            paths.removeAt(i - 1);
    }
}
