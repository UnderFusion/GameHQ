#include "ui/GalleryModel.h"

#include "storage/CaptureQueries.h"

#include <QDateTime>
#include <QFutureWatcher>
#include <QPromise>
#include <QThreadPool>
#include <QList>
#include <QLocale>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include "core/MediaIdentity.h"

QString GalleryModel::formattedDate(const QString& isoDate)
{
    const QDateTime dateTime = QDateTime::fromString(isoDate, Qt::ISODate).toLocalTime();
    return dateTime.isValid() ? QLocale().toString(dateTime, QLocale::ShortFormat) : isoDate;
}

namespace
{
// Roles whose value differs between the row a view cached and the record it
// just re-read, so a targeted update announces only what changed.
QList<int> changedCaptureRoles(const CaptureRecord& before, const CaptureRecord& after)
{
    QList<int> roles;
    if (before.filePath != after.filePath)
        roles << GalleryModel::FilePathRole << GalleryModel::FileUrlRole;
    if (before.type != after.type)
        roles << GalleryModel::TypeRole;
    if (before.gameName != after.gameName)
        roles << GalleryModel::GameNameRole;
    if (before.createdAt != after.createdAt)
        roles << GalleryModel::DateTextRole;
    if (before.isFavorite != after.isFavorite)
        roles << GalleryModel::FavoriteRole;
    if (before.thumbnailPath != after.thumbnailPath)
        roles << GalleryModel::ThumbnailRole;
    if (before.source != after.source)
        roles << GalleryModel::SourceRole;
    return roles;
}
} // namespace

GalleryModel::GalleryModel(CaptureDatabase* db, QObject* parent, Load load)
    : QAbstractListModel(parent)
    , m_db(db)
{
    const auto invalidateRows = [this] { m_rowsById.clear(); };
    connect(this, &GalleryModel::rowsInserted, this, invalidateRows);
    connect(this, &GalleryModel::rowsRemoved, this, invalidateRows);
    connect(this, &GalleryModel::modelReset, this, invalidateRows);
    connect(m_db, &CaptureDatabase::favoriteChanged, this, [this](int id, bool favorite) {
        for (int row = 0; row < m_items.size(); ++row) {
            if (m_items.at(row).id != id)
                continue;
            if (m_category == QLatin1String("favorites") && !favorite) {
                beginRemoveRows({}, row, row);
                m_items.removeAt(row);
                endRemoveRows();
            } else {
                m_items[row].isFavorite = favorite;
                emit dataChanged(index(row), index(row), { FavoriteRole });
            }
            return;
        }
        if (favorite && m_category == QLatin1String("favorites"))
            addCapture(id);
    });
    m_deferred = load == Load::OnFirstFilter;
    if (!m_deferred)
        refresh();
}

int GalleryModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_items.size();
}

QVariant GalleryModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= m_items.size())
        return {};
    const CaptureRecord& r = m_items.at(index.row());
    switch (role) {
    case FilePathRole:  return r.filePath;
    case FileUrlRole:   return QUrl::fromLocalFile(r.filePath);
    case TypeRole:      return r.type;
    case GameNameRole:  return r.gameName;
    case DateTextRole:  return formattedDate(r.createdAt);
    case FavoriteRole:  return r.isFavorite;
    case ThumbnailRole: {
        const auto revision = m_thumbnailRevision.value(r.id);
        return revision && !r.thumbnailPath.isEmpty()
            ? r.thumbnailPath + QStringLiteral("?v=%1").arg(revision) : r.thumbnailPath;
    }
    case SourceRole:    return r.source;
    }
    return {};
}

QHash<int, QByteArray> GalleryModel::roleNames() const
{
    return {
        { FilePathRole,  "filePath" },
        { FileUrlRole,   "fileUrl" },
        { TypeRole,      "captureType" },
        { GameNameRole,  "gameName" },
        { DateTextRole,  "dateText" },
        { FavoriteRole,  "favorite" },
        { ThumbnailRole, "thumbnail" },
        { SourceRole,    "source" },
    };
}

void GalleryModel::setFilter(const QString& category, int gameId)
{
    m_category = category;
    m_gameId = gameId;
    refresh();
    emit filterChanged();
}

void GalleryModel::refresh()
{
    m_deferred = false;
    beginResetModel();
    m_items = m_db->listCaptures(m_category, m_gameId);
    endResetModel();
}

void GalleryModel::sync()
{
    if (m_deferred)
        return;
    const QVector<CaptureRecord> next = m_db->listCaptures(m_category, m_gameId);
    QSet<int> nextIds;
    for (const CaptureRecord& r : next)
        nextIds.insert(r.id);
    QSet<int> currentIds;
    for (const CaptureRecord& r : m_items)
        currentIds.insert(r.id);

    // Rows present in both lists must keep their relative order, otherwise a
    // remove/insert diff cannot express the change.
    QVector<int> survivorsNow;
    for (const CaptureRecord& r : m_items) {
        if (nextIds.contains(r.id))
            survivorsNow.append(r.id);
    }
    QVector<int> survivorsNext;
    for (const CaptureRecord& r : next) {
        if (currentIds.contains(r.id))
            survivorsNext.append(r.id);
    }
    if (survivorsNow != survivorsNext) {
        refresh();
        return;
    }

    for (int row = m_items.size() - 1; row >= 0; --row) {
        if (nextIds.contains(m_items.at(row).id))
            continue;
        beginRemoveRows({}, row, row);
        m_items.removeAt(row);
        endRemoveRows();
    }
    for (int row = 0; row < next.size(); ++row) {
        const CaptureRecord& r = next.at(row);
        if (row < m_items.size() && m_items.at(row).id == r.id) {
            CaptureRecord& current = m_items[row];
            const QList<int> roles = changedCaptureRoles(current, r);
            if (!roles.isEmpty()) {
                current = r;
                emit dataChanged(index(row), index(row), roles);
            }
            continue;
        }
        beginInsertRows({}, row, row);
        m_items.insert(row, r);
        endInsertRows();
    }
}

void GalleryModel::removeLibraryRecords(const QSet<qint64>& ids)
{
    const auto removed = [&](const CaptureRecord& row) { return ids.contains(row.id); };
    if (std::none_of(m_items.cbegin(), m_items.cend(), removed))
        return;
    if (m_category == QLatin1String("recent")) {
        // Fill the now-empty slots in this bounded view with older captures.
        refresh();
        return;
    }
    // Nothing to re-query or stat, and one notification for a bulk change.
    beginResetModel();
    m_items.erase(std::remove_if(m_items.begin(), m_items.end(), removed), m_items.end());
    endResetModel();
}

void GalleryModel::retranslate()
{
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(m_items.size() - 1), { DateTextRole });
}

void GalleryModel::addCapture(int captureId)
{
    if (m_deferred)
        return;
    for (int row = 0; row < m_items.size(); ++row) {
        if (m_items.at(row).id != captureId)
            continue;
        // A scan can list the file before its commit lands, and the commit then
        // promotes that same row by source. Re-read just this record and report
        // the roles that changed: row identity, selection, favorite state and
        // valid game metadata stay in place, and nothing is reloaded. A commit
        // that changed nothing (a repeated publish) emits nothing.
        const std::optional<CaptureRecord> fresh = m_db->captureInView(captureId, m_category, m_gameId);
        if (!fresh)
            return;
        const QList<int> roles = changedCaptureRoles(m_items.at(row), *fresh);
        if (roles.isEmpty())
            return;
        m_items[row] = *fresh;
        emit dataChanged(index(row), index(row), roles);
        return;
    }
    const std::optional<CaptureRecord> record = m_db->captureInView(captureId, m_category, m_gameId);
    if (!record)
        return;
    // m_items is in the query's order: created_at DESC, id DESC.
    const auto after = [&](const CaptureRecord& listed) {
        return listed.createdAt > record->createdAt
            || (listed.createdAt == record->createdAt && listed.id > record->id);
    };
    const int row = int(std::partition_point(m_items.cbegin(), m_items.cend(), after) - m_items.cbegin());
    const bool recent = m_category == QLatin1String("recent");
    if (recent && row >= CaptureQueries::kRecentLimit)
        return;
    beginInsertRows({}, row, row);
    m_items.insert(row, *record);
    endInsertRows();
    if (recent && m_items.size() > CaptureQueries::kRecentLimit) {
        const int first = CaptureQueries::kRecentLimit;
        beginRemoveRows({}, first, int(m_items.size()) - 1);
        m_items.resize(first);
        endRemoveRows();
    }
}

void GalleryModel::refreshThumbnails(const QStringList& paths)
{
    if (paths.isEmpty())
        return;
    const QSet<QString> repaired(paths.cbegin(), paths.cend());
    for (int i = 0; i < m_items.size(); ++i) {
        auto& row = m_items[i];
        if (!repaired.contains(row.filePath))
            continue;
        row.thumbnailPath = m_db->thumbnailForCapture(row.filePath);
        m_thumbnailRevision.insert(row.id, ++m_revision);
        emit dataChanged(index(i), index(i), {ThumbnailRole});
    }
}

void GalleryModel::setThumbnail(int captureId, const QString& thumbnailPath)
{
    for (int row = 0; row < m_items.size(); ++row) {
        CaptureRecord& r = m_items[row];
        if (r.id != captureId)
            continue;
        if (r.thumbnailPath == thumbnailPath)
            return;
        r.thumbnailPath = thumbnailPath;
        const QModelIndex idx = index(row);
        emit dataChanged(idx, idx, { ThumbnailRole });
        return;
    }
}

void GalleryModel::toggleFavorite(int row)
{
    if (row < 0 || row >= m_items.size())
        return;
    const auto& item = m_items.at(row);
    m_db->setFavorite(item.id, !item.isFavorite);
}

const CaptureRecord* GalleryModel::record(int row) const
{
    if (row < 0 || row >= m_items.size())
        return nullptr;
    return &m_items.at(row);
}

int GalleryModel::rowForCapture(int id) const
{
    if (m_rowsById.isEmpty()) {
        m_rowsById.reserve(m_items.size());
        for (int i = 0; i < m_items.size(); ++i)
            m_rowsById.insert(m_items.at(i).id, i);
    }
    return m_rowsById.value(id, -1);
}

QVariantList GalleryModel::deletionTargets(const QVariantList& rows) const
{
    QVariantList targets;
    for (const auto& value : rows) {
        bool ok;
        const auto* r = record(value.toInt(&ok));
        if (!ok || !r)
            continue;
        const auto identity = MediaIdentity::snapshot(r->filePath);
        if (!identity.isEmpty())
            targets.append(QVariantMap{{"id", r->id}, {"file", r->filePath}, {"identity", identity}});
    }
    return targets;
}

void GalleryModel::cancelDeletionPreview()
{
    ++m_previewGeneration;
    m_preview.cancel();
}

void GalleryModel::previewDeletion(const QVariantList& rows)
{
    startDeletionPreview(rows, [](const QString& file) { return MediaIdentity::snapshot(file); });
}

void GalleryModel::startDeletionPreview(const QVariantList& rows,
                                        std::function<QString(const QString&)> identify)
{
    cancelDeletionPreview();
    // Freeze the selection on the GUI thread. The worker never reads the
    // model or the database, and can stop between any two filesystem calls.
    QVector<QPair<int, QString>> selected;
    selected.reserve(rows.size());
    QSet<int> seen;
    for (const auto& value : rows) {
        bool ok;
        const auto* item = record(value.toInt(&ok));
        if (!ok || !item)
            return;
        if (!seen.contains(item->id)) {
            selected.append({item->id, item->filePath});
            seen.insert(item->id);
        }
    }
    if (selected.isEmpty())
        return;
    QPromise<QVariantList> promise;
    promise.start();
    m_preview = promise.future();
    auto* watcher = new QFutureWatcher<QVariantList>(this);
    connect(watcher, &QFutureWatcher<QVariantList>::finished, this,
            [this, watcher, generation = m_previewGeneration] {
        watcher->deleteLater();
        if (generation == m_previewGeneration && !watcher->isCanceled()
            && watcher->future().resultCount())
            emit deletionPreviewReady(watcher->result());
    });
    connect(this, &QObject::destroyed, watcher, &QFutureWatcher<QVariantList>::cancel);
    watcher->setFuture(m_preview);
    QThreadPool::globalInstance()->start([selected = std::move(selected),
        identify = std::move(identify), promise = std::move(promise)]() mutable {
        QVariantList targets;
        targets.reserve(selected.size());
        for (const auto& [id, file] : selected) {
            if (promise.isCanceled())
                break;
            // An empty identity is never eligible for deletion. Keep it so
            // the existing per-file result reports the failed item.
            targets.append(QVariantMap{{"id", id}, {"file", file}, {"identity", identify(file)}});
        }
        if (!promise.isCanceled())
            promise.addResult(std::move(targets));
        promise.finish();
    });
}

QVariantList GalleryModel::confirmedRows(const QVariantList& targets) const
{
    QSet<int> seen;
    QVariantList confirmed;
    for (const auto& target : targets) {
        const auto map = target.toMap();
        const int row = rowForCapture(map.value("id").toInt());
        const auto* r = record(row);
        const auto expected = map.value("identity").toString();
        if (r && !seen.contains(r->id) && r->filePath == map.value("file").toString() && !expected.isEmpty()
            && expected == MediaIdentity::snapshot(r->filePath)) {
            confirmed.append(row);
            seen.insert(r->id);
        }
    }
    return confirmed;
}

int GalleryModel::rowOf(const QString& filePath) const
{
    if (filePath.isEmpty())
        return -1;
    for (int row = 0; row < m_items.size(); ++row) {
        if (m_items.at(row).filePath == filePath)
            return row;
    }
    return -1;
}

QVariantMap GalleryModel::get(int row) const
{
    const CaptureRecord* r = record(row);
    if (!r)
        return {};
    return {
        { QStringLiteral("captureId"),   r->id },
        { QStringLiteral("filePath"),    r->filePath },
        { QStringLiteral("fileUrl"),     QUrl::fromLocalFile(r->filePath) },
        { QStringLiteral("captureType"), r->type },
        { QStringLiteral("gameName"),    r->gameName },
        { QStringLiteral("dateText"),    formattedDate(r->createdAt) },
        { QStringLiteral("favorite"),    r->isFavorite },
        { QStringLiteral("thumbnail"),   data(index(row), ThumbnailRole) },
    };
}
