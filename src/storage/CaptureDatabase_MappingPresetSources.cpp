// Historical mapping preset sources and their promotion lifecycle.
#include "storage/CaptureDatabase.h"
#include "storage/CaptureDatabase_MappingPresetDetail.h"
#include "storage/SqlTransaction.h"

#include <QDebug>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

using MappingPresetStorageDetail::mappingNow;

namespace
{
bool knownSourceStatus(const QString& status)
{
    return status == QLatin1String("unverified") || status == QLatin1String("promoted")
        || status == QLatin1String("retired");
}

MappingPresetSource mappingSourceFromQuery(const QSqlQuery& q)
{
    MappingPresetSource source;
    source.deviceGroup       = q.value(0).toString();
    source.sourceKey         = q.value(1).toString();
    source.convertedPresetId = q.value(2).toString();
    source.status            = q.value(3).toString();
    source.createdAt         = q.value(4).toString();
    source.promotedAt        = q.value(5).toString();
    source.note              = q.value(6).toString();
    return source;
}
} // namespace

QString CaptureDatabase::createUnverifiedMigrationSource(const QString& deviceGroup,
                                                         const QString& name,
                                                         const QVector<MappingPresetRow>& rows,
                                                         const QString& sourceKey)
{
    if (!isMappingDeviceGroup(deviceGroup) || sourceKey.isEmpty())
        return QString();
    if (name.trimmed().isEmpty() || mappingPresetNameKey(name).isEmpty())
        return QString();
    if (!isValidPresetContent(deviceGroup, rows))
        return QString();

    // One transaction for all three writes (correction B): a crash after the
    // preset landed but before its source link exists would otherwise leave an
    // orphan preset that every retry duplicates.
    SqlTransaction transaction(m_db);
    if (!transaction.begin()) {
        qWarning() << "DB: could not open migration source transaction:"
                   << m_db.lastError().text();
        return QString();
    }
    const QString id = insertMappingPresetMetadata(deviceGroup, name,
                                                   QStringLiteral("migration"));
    if (id.isEmpty()) {
        qWarning() << "DB: createUnverifiedMigrationSource metadata failed:"
                   << m_db.lastError().text();
        return QString();
    }
    if (!insertMappingPresetRows(id, rows)) {
        return QString();
    }
    MappingPresetSource source;
    source.deviceGroup = deviceGroup;
    source.sourceKey = sourceKey;
    source.convertedPresetId = id;
    source.status = QStringLiteral("unverified");
    if (!upsertMappingPresetSource(source)) {
        qWarning() << "DB: createUnverifiedMigrationSource source link failed:"
                   << m_db.lastError().text();
        return QString();
    }
    if (!transaction.commit()) {
        qWarning() << "DB: migration source transaction commit failed:"
                   << m_db.lastError().text();
        return QString();
    }
    return id;
}

QVector<MappingPresetSource> CaptureDatabase::listMappingPresetSources(
    const QString& deviceGroup) const
{
    QVector<MappingPresetSource> out;
    QSqlQuery q(m_db);
    if (deviceGroup.isEmpty()) {
        q.prepare(QStringLiteral(
            "SELECT device_group, source_key, converted_preset_id, status, created_at, "
            "promoted_at, note FROM mapping_preset_sources ORDER BY device_group, source_key"));
    } else {
        q.prepare(QStringLiteral(
            "SELECT device_group, source_key, converted_preset_id, status, created_at, "
            "promoted_at, note FROM mapping_preset_sources WHERE device_group = :group "
            "ORDER BY source_key"));
        q.bindValue(QStringLiteral(":group"), deviceGroup);
    }
    if (!q.exec()) {
        qWarning() << "DB: listMappingPresetSources failed:" << q.lastError().text();
        return out;
    }
    while (q.next())
        out.append(mappingSourceFromQuery(q));
    return out;
}

MappingPresetSource CaptureDatabase::mappingPresetSource(const QString& deviceGroup,
                                                         const QString& sourceKey) const
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT device_group, source_key, converted_preset_id, status, created_at, promoted_at, "
        "note FROM mapping_preset_sources WHERE device_group = :group AND source_key = :key"));
    q.bindValue(QStringLiteral(":group"), deviceGroup);
    q.bindValue(QStringLiteral(":key"), sourceKey);
    if (!q.exec()) {
        qWarning() << "DB: mappingPresetSource failed:" << q.lastError().text();
        return MappingPresetSource{};
    }
    return q.next() ? mappingSourceFromQuery(q) : MappingPresetSource{};
}

bool CaptureDatabase::upsertMappingPresetSource(const MappingPresetSource& source)
{
    if (!isMappingDeviceGroup(source.deviceGroup) || source.sourceKey.isEmpty())
        return false;
    const QString status = source.status.isEmpty() ? QStringLiteral("unverified") : source.status;
    if (!knownSourceStatus(status))
        return false;
    // `promoted` is the durable outcome of runtime proof, not bookkeeping: only
    // promoteMappingPresetSource() may write it. A row that already is promoted
    // is terminal here too — relinking or downgrading it would separate the
    // evidence from the assignment it proved.
    if (status == QLatin1String("promoted"))
        return false;
    if (mappingPresetSource(source.deviceGroup, source.sourceKey).status
        == QLatin1String("promoted"))
        return false;
    if (!source.convertedPresetId.isEmpty()) {
        const MappingPreset converted = mappingPreset(source.convertedPresetId);
        if (converted.id.isEmpty() || converted.deviceGroup != source.deviceGroup)
            return false;
    }

    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "INSERT INTO mapping_preset_sources "
        "(device_group, source_key, converted_preset_id, status, created_at, promoted_at, note) "
        "VALUES (:group, :key, :preset, :status, :created, NULL, IFNULL(:note, '')) "
        "ON CONFLICT(device_group, source_key) DO UPDATE SET "
        "converted_preset_id = excluded.converted_preset_id, status = excluded.status, "
        "note = excluded.note "
        "WHERE mapping_preset_sources.status <> 'promoted'"));
    q.bindValue(QStringLiteral(":group"), source.deviceGroup);
    q.bindValue(QStringLiteral(":key"), source.sourceKey);
    q.bindValue(QStringLiteral(":preset"),
                source.convertedPresetId.isEmpty() ? QVariant() : source.convertedPresetId);
    q.bindValue(QStringLiteral(":status"), status);
    q.bindValue(QStringLiteral(":created"),
                source.createdAt.isEmpty() ? mappingNow() : source.createdAt);
    q.bindValue(QStringLiteral(":note"), source.note);
    if (!q.exec() || q.numRowsAffected() != 1) {
        qWarning() << "DB: upsertMappingPresetSource failed:" << q.lastError().text();
        return false;
    }
    // Deliberately no assignment write here: a migrated key is not an active
    // target until runtime proves it (docs/mapping-presets.md section 6).
    return true;
}

bool CaptureDatabase::setMappingPresetSourceStatus(const QString& deviceGroup,
                                                   const QString& sourceKey,
                                                   const QString& status)
{
    if (!isMappingDeviceGroup(deviceGroup) || sourceKey.isEmpty())
        return false;
    // `promoted` needs the atomic assignment + bookkeeping path, and a promoted
    // row cannot be downgraded through this generic setter either.
    if (!knownSourceStatus(status) || status == QLatin1String("promoted"))
        return false;

    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "UPDATE mapping_preset_sources SET status = :status, promoted_at = NULL "
        "WHERE device_group = :group AND source_key = :key AND status <> 'promoted'"));
    q.bindValue(QStringLiteral(":status"), status);
    q.bindValue(QStringLiteral(":group"), deviceGroup);
    q.bindValue(QStringLiteral(":key"), sourceKey);
    if (!q.exec() || q.numRowsAffected() != 1) {
        qWarning() << "DB: setMappingPresetSourceStatus failed:" << q.lastError().text();
        return false;
    }
    return true;
}

bool CaptureDatabase::promoteMappingPresetSource(const QString& deviceGroup,
                                                 const QString& sourceKey,
                                                 const QString& controllerKey)
{
    // A durable pad identity only exists in the controller group, and the
    // transition needs every part of it to make sense.
    if (deviceGroup != QLatin1String("controller") || sourceKey.isEmpty()
        || controllerKey.isEmpty())
        return false;

    const MappingPresetSource source = mappingPresetSource(deviceGroup, sourceKey);
    if (source.sourceKey.isEmpty() || source.status != QLatin1String("unverified"))
        return false;
    const MappingPreset converted = mappingPreset(source.convertedPresetId);
    if (converted.id.isEmpty() || converted.deviceGroup != deviceGroup)
        return false;

    SqlTransaction transaction(m_db);
    if (!transaction.begin()) {
        qWarning() << "DB: could not open mapping promotion transaction:"
                   << m_db.lastError().text();
        return false;
    }
    // Half one: the durable assignment the runtime identity proof authorizes.
    if (!upsertMappingAssignmentRow(deviceGroup, QStringLiteral("controller"), controllerKey,
                                    source.convertedPresetId, -1)) {
        qWarning() << "DB: promoteMappingPresetSource assignment failed:" << sourceKey;
        return false;
    }
    // Half two: the source itself, and only while it is still unverified, so a
    // generic write can never be overwritten into a false promotion.
    QSqlQuery mark(m_db);
    mark.prepare(QStringLiteral(
        "UPDATE mapping_preset_sources SET status = 'promoted', promoted_at = :now "
        "WHERE device_group = :group AND source_key = :key AND status = 'unverified'"));
    mark.bindValue(QStringLiteral(":now"), mappingNow());
    mark.bindValue(QStringLiteral(":group"), deviceGroup);
    mark.bindValue(QStringLiteral(":key"), sourceKey);
    if (!mark.exec() || mark.numRowsAffected() != 1) {
        qWarning() << "DB: promoteMappingPresetSource status failed:" << mark.lastError().text();
        return false;
    }
    if (!transaction.commit()) {
        qWarning() << "DB: mapping promotion transaction commit failed:"
                   << m_db.lastError().text();
        return false;
    }
    return true;
}
