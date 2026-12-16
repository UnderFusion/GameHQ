#include "capture/SegmentLease.h"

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

        void remove() const {
            if (!path.isEmpty() && (!canRemove || canRemove(path)))
                QFile::remove(path);
        }
    };
    QMutex mutex;
    QHash<QString, int> references;
    QHash<QString, RetiredFile> retiredPaths;
    quint64 nextOwner = 0;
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
                r.retiredPaths.take(key).remove();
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
    if (r.references.contains(pathKey(path)))
        return false;
    return QFile::remove(path) || !QFile::exists(path);
}

bool SegmentLease::isRetired(const QString& path)
{
    auto& r = registry();
    QMutexLocker lock(&r.mutex);
    return r.retiredPaths.contains(pathKey(path));
}

void SegmentLease::removeWhenUnleased(const QString& path,
                                      std::function<bool(const QString&)> canRemove)
{
    auto& r = registry();
    QMutexLocker lock(&r.mutex);
    const QString key = pathKey(path);
    Registry::RetiredFile retired{path, std::move(canRemove)};
    if (r.references.contains(key)) {
        // A later recorder without a guard must not weaken a queued check.
        const auto previous = r.retiredPaths.constFind(key);
        if (previous == r.retiredPaths.cend() || retired.canRemove)
            r.retiredPaths.insert(key, std::move(retired));
    } else {
        retired.remove();
    }
}

void SegmentLease::trim(QStringList& paths, int keep)
{
    const qsizetype cutoff = paths.size() - qMax(0, keep);
    for (qsizetype i = cutoff; i > 0; --i) {
        if (removeIfUnleased(paths.at(i - 1)))
            paths.removeAt(i - 1);
    }
}
