#pragma once
#include <QAbstractListModel>
#include <QSet>
#include <QVariantMap>
#include <QFuture>
#include <functional>
#include "storage/CaptureDatabase.h"

// List model over CaptureDatabase for the QML gallery grid.
class GalleryModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString category READ category NOTIFY filterChanged)
    Q_PROPERTY(int gameId READ gameId NOTIFY filterChanged)
public:
    enum Roles {
        FilePathRole = Qt::UserRole + 1,
        FileUrlRole,
        TypeRole,
        GameNameRole,
        DateTextRole,
        FavoriteRole,
        ThumbnailRole,
        SourceRole,
    };

    enum class Load { Immediate, OnFirstFilter };
    explicit GalleryModel(CaptureDatabase* db, QObject* parent = nullptr, Load load = Load::Immediate);

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // category: all | recent | favorites | screenshots | clips; gameId ≥ 0 filters.
    // Q_INVOKABLE so a second instance (the overlay's own GalleryModel, kept
    // separate from the main window's filter state) can be driven directly
    // from QML instead of through AppController.
    Q_INVOKABLE void setFilter(const QString& category, int gameId = -1);
    Q_INVOKABLE void refresh();
    // Re-reads the same filter and applies only the difference as row
    // removes/inserts, so a file vanishing from disk does not reset the view:
    // selection, scroll position and the overlay's current capture survive.
    // Falls back to refresh() when the surviving rows changed order.
    void sync();
    void refreshThumbnails(const QStringList& paths);
    void removeLibraryRecords(const QSet<qint64>& ids);
    Q_INVOKABLE void retranslate();
    Q_INVOKABLE void toggleFavorite(int row);
    // A capture just committed: inserts that one row where the view's order
    // puts it (newest first, id breaking ties), if the view lists it at all.
    // When a scan already listed it (a source promotion), the same row is
    // re-read in place and only the roles that changed are announced. No full
    // query and no reset, so selection and scroll position survive.
    void addCapture(int captureId);
    // A thumbnail generated after the row was listed: updates that row only.
    void setThumbnail(int captureId, const QString& thumbnailPath);
    const CaptureRecord* record(int row) const;

    // Convenience accessor for QML code outside a delegate context (e.g. the
    // lightbox viewer), which cannot call the protected data()/index() pair
    // by role id directly.
    Q_INVOKABLE QVariantMap get(int row) const;
    // Row of the capture at filePath in the current filter, or -1.
    Q_INVOKABLE int rowForCapture(int id) const;
    Q_INVOKABLE QVariantList deletionTargets(const QVariantList& rows) const;
    Q_INVOKABLE void previewDeletion(const QVariantList& rows);
    Q_INVOKABLE void cancelDeletionPreview();
    void startDeletionPreview(const QVariantList& rows,
                              std::function<QString(const QString&)> identify);
    Q_INVOKABLE QVariantList confirmedRows(const QVariantList& targets) const;
    Q_INVOKABLE int rowOf(const QString& filePath) const;

    QString category() const { return m_category; }
    int gameId() const { return m_gameId; }

signals:
    void filterChanged();
    void deletionPreviewReady(const QVariantList& targets);

private:
    static QString formattedDate(const QString& isoDate);
    CaptureDatabase* m_db;
    bool m_deferred = false;
    QString m_category = QStringLiteral("all");
    int m_gameId = -1;
    mutable QHash<int, int> m_rowsById;
    QHash<int, quint64> m_thumbnailRevision;
    quint64 m_revision = 0;
    QVector<CaptureRecord> m_items;
    QFuture<QVariantList> m_preview;
    quint64 m_previewGeneration = 0;
};
