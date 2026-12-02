// Typed target assignments and atomic preset-and-assignment writes.
#include "storage/CaptureDatabase.h"
#include "storage/CaptureDatabase_MappingPresetDetail.h"
#include "storage/SqlTransaction.h"
#include "core/GameIdentity.h"

#include <QDebug>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

using MappingPresetStorageDetail::mappingNow;

bool CaptureDatabase::isMappingTargetKind(const QString& targetKind)
{
    return targetKind == QLatin1String("controller") || targetKind == QLatin1String("legacy_slot")
        || targetKind == QLatin1String("game") || targetKind == QLatin1String("group_default");
}

QVector<MappingAssignment> CaptureDatabase::listMappingAssignments(
    const QString& deviceGroup) const
{
    QVector<MappingAssignment> out;
    QSqlQuery q(m_db);
    if (deviceGroup.isEmpty()) {
        q.prepare(QStringLiteral(
            "SELECT id, device_group, preset_id, target_kind, target_key, game_row_id "
            "FROM mapping_assignments ORDER BY device_group, target_kind, target_key"));
    } else {
        q.prepare(QStringLiteral(
            "SELECT id, device_group, preset_id, target_kind, target_key, game_row_id "
            "FROM mapping_assignments WHERE device_group = :group "
            "ORDER BY target_kind, target_key"));
        q.bindValue(QStringLiteral(":group"), deviceGroup);
    }
    if (!q.exec()) {
        qWarning() << "DB: listMappingAssignments failed:" << q.lastError().text();
        return out;
    }
    while (q.next()) {
        MappingAssignment assignment;
        assignment.id          = q.value(0).toInt();
        assignment.deviceGroup = q.value(1).toString();
        assignment.presetId    = q.value(2).toString();
        assignment.targetKind  = q.value(3).toString();
        assignment.targetKey   = q.value(4).toString();
        assignment.gameRowId   = q.value(5).isNull() ? -1 : q.value(5).toInt();
        out.append(assignment);
    }
    return out;
}

MappingAssignment CaptureDatabase::mappingAssignment(const QString& deviceGroup,
                                                     const QString& targetKind,
                                                     const QString& targetKey) const
{
    // Game lookups accept any equivalent spelling of the executable path and
    // match the canonical row the write path stored (see setMappingAssignment).
    const QString key =
        targetKind == QLatin1String("game") ? GameIdentity::executableKey(targetKey) : targetKey;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id, device_group, preset_id, target_kind, target_key, game_row_id "
        "FROM mapping_assignments "
        "WHERE device_group = :group AND target_kind = :kind AND target_key = IFNULL(:key, '')"));
    q.bindValue(QStringLiteral(":group"), deviceGroup);
    q.bindValue(QStringLiteral(":kind"), targetKind);
    q.bindValue(QStringLiteral(":key"), key);
    if (!q.exec()) {
        qWarning() << "DB: mappingAssignment failed:" << q.lastError().text();
        return MappingAssignment{};
    }
    if (!q.next())
        return MappingAssignment{};
    MappingAssignment assignment;
    assignment.id          = q.value(0).toInt();
    assignment.deviceGroup = q.value(1).toString();
    assignment.presetId    = q.value(2).toString();
    assignment.targetKind  = q.value(3).toString();
    assignment.targetKey   = q.value(4).toString();
    assignment.gameRowId   = q.value(5).isNull() ? -1 : q.value(5).toInt();
    return assignment;
}

bool CaptureDatabase::upsertMappingAssignmentRow(const QString& deviceGroup,
                                                 const QString& targetKind,
                                                 const QString& targetKey,
                                                 const QString& presetId, int gameRowId)
{
    const QString now = mappingNow();
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "INSERT INTO mapping_assignments "
        "(device_group, target_kind, target_key, preset_id, game_row_id, created_at, updated_at) "
        "VALUES (:group, :kind, IFNULL(:key, ''), :preset, :game, :created, :updated) "
        "ON CONFLICT(device_group, target_kind, target_key) DO UPDATE SET "
        "preset_id = excluded.preset_id, game_row_id = excluded.game_row_id, "
        "updated_at = excluded.updated_at"));
    q.bindValue(QStringLiteral(":group"), deviceGroup);
    q.bindValue(QStringLiteral(":kind"), targetKind);
    q.bindValue(QStringLiteral(":key"), targetKey);
    q.bindValue(QStringLiteral(":preset"), presetId);
    // Only a `game` target can carry a row id, and it stays optional: the
    // assignment matches on the executable key alone.
    q.bindValue(QStringLiteral(":game"),
                targetKind == QLatin1String("game") && gameRowId > 0 ? QVariant(gameRowId)
                                                                     : QVariant());
    q.bindValue(QStringLiteral(":created"), now);
    q.bindValue(QStringLiteral(":updated"), now);
    if (!q.exec()) {
        qWarning() << "DB: mapping assignment write failed:" << q.lastError().text();
        return false;
    }
    return true;
}

bool CaptureDatabase::validateMappingAssignmentTarget(const QString& deviceGroup,
                                                      const QString& targetKind,
                                                      const QString& targetKey,
                                                      QString* canonicalKey, QString* error) const
{
    // The one target rule every assignment writer shares (cpo-p06): the public
    // set path and the atomic create/ensure paths can never disagree about what
    // a valid target is. Game keys are canonicalized exactly once, here.
    const auto reject = [error](const QString& reason) {
        if (error)
            *error = reason;
        return false;
    };
    if (!isMappingDeviceGroup(deviceGroup))
        return reject(QStringLiteral("unknown device group"));
    if (!isMappingTargetKind(targetKind))
        return reject(QStringLiteral("unknown target kind"));
    const QString key =
        targetKind == QLatin1String("game") ? GameIdentity::executableKey(targetKey) : targetKey;
    if (targetKind == QLatin1String("group_default")) {
        if (!key.isEmpty())
            return reject(QStringLiteral("group_default takes no key"));
    } else if (key.isEmpty()) {
        return reject(QStringLiteral("empty target key"));
    }
    if ((targetKind == QLatin1String("controller") || targetKind == QLatin1String("legacy_slot"))
        && deviceGroup != QLatin1String("controller")) {
        return reject(QStringLiteral("controller targets only exist in the controller group"));
    }
    if (canonicalKey)
        *canonicalKey = key;
    return true;
}

bool CaptureDatabase::setMappingAssignment(const QString& deviceGroup, const QString& targetKind,
                                           const QString& targetKey, const QString& presetId,
                                           int gameRowId)
{
    if (!isMappingDeviceGroup(deviceGroup) || !isMappingTargetKind(targetKind))
        return false;
    // Game targets are persisted in the one canonical executable form
    // (GameIdentity::executableKey), whatever spelling the caller supplies: a
    // writer can never create two canonically equivalent game rows, and the
    // resolver's lookup runs through the same boundary. The text is still never
    // classified here - only `game` targets are normalized; `controller-…`,
    // `xinput.slotN` and provider keys stay opaque.
    QString key;
    if (!validateMappingAssignmentTarget(deviceGroup, targetKind, targetKey, &key, nullptr))
        return false;
    const MappingPreset preset = mappingPreset(presetId);
    if (preset.id.isEmpty() || preset.deviceGroup != deviceGroup)
        return false;

    SqlTransaction transaction(m_db);
    if (!transaction.begin()) {
        qWarning() << "DB: could not open mapping assignment transaction:"
                   << m_db.lastError().text();
        return false;
    }
    if (!upsertMappingAssignmentRow(deviceGroup, targetKind, key, presetId, gameRowId)) {
        qWarning() << "DB: setMappingAssignment failed for target" << targetKind << key;
        return false;
    }
    if (!transaction.commit()) {
        qWarning() << "DB: mapping assignment transaction commit failed:"
                   << m_db.lastError().text();
        return false;
    }
    return true;
}

bool CaptureDatabase::clearMappingAssignment(const QString& deviceGroup, const QString& targetKind,
                                             const QString& targetKey)
{
    // Same canonical boundary as the game write path: any equivalent spelling
    // clears the one canonical game row.
    const QString key =
        targetKind == QLatin1String("game") ? GameIdentity::executableKey(targetKey) : targetKey;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "DELETE FROM mapping_assignments "
        "WHERE device_group = :group AND target_kind = :kind AND target_key = IFNULL(:key, '')"));
    q.bindValue(QStringLiteral(":group"), deviceGroup);
    q.bindValue(QStringLiteral(":kind"), targetKind);
    q.bindValue(QStringLiteral(":key"), key);
    if (!q.exec()) {
        qWarning() << "DB: clearMappingAssignment failed:" << q.lastError().text();
        return false;
    }
    return true;
}

QString CaptureDatabase::createMappingPresetAssigned(const QString& deviceGroup,
                                                     const QString& name,
                                                     const QVector<MappingPresetRow>& rows,
                                                     const QString& targetKind,
                                                     const QString& targetKey, int gameRowId)
{
    // One transaction for metadata + content + the target assignment: a failure
    // can leave neither an orphan preset nor a partial assignment (cpo-p06).
    if (!isMappingDeviceGroup(deviceGroup))
        return QString();
    if (name.trimmed().isEmpty() || mappingPresetNameKey(name).isEmpty()
        || isReservedMappingPresetName(name))
        return QString();
    if (!isValidPresetContent(deviceGroup, rows))
        return QString();
    QString key;
    if (!validateMappingAssignmentTarget(deviceGroup, targetKind, targetKey, &key, nullptr))
        return QString();

    SqlTransaction transaction(m_db);
    if (!transaction.begin()) {
        qWarning() << "DB: could not open preset+assignment transaction:" << m_db.lastError().text();
        return QString();
    }
    const QString id = insertMappingPresetMetadata(deviceGroup, name, QStringLiteral("user"));
    if (id.isEmpty() || !insertMappingPresetRows(id, rows)
        || !upsertMappingAssignmentRow(deviceGroup, targetKind, key, id, gameRowId)) {
        qWarning() << "DB: createMappingPresetAssigned failed:" << m_db.lastError().text();
        return QString();
    }
    if (!transaction.commit()) {
        qWarning() << "DB: preset+assignment transaction commit failed:" << m_db.lastError().text();
        return QString();
    }
    return id;
}

QString CaptureDatabase::assignMappingTargetToBuiltin(const QString& deviceGroup,
                                                      const QString& targetKind,
                                                      const QString& targetKey, int gameRowId)
{
    QString key;
    if (!validateMappingAssignmentTarget(deviceGroup, targetKind, targetKey, &key, nullptr))
        return QString();
    const QString reservedId = builtinMappingPresetId(deviceGroup);
    if (reservedId.isEmpty())
        return QString();

    // Ensure + assign in ONE transaction: a user who selects "Built-in
    // defaults" can never end up with an assignment that points at a preset the
    // same operation failed to create.
    SqlTransaction transaction(m_db);
    if (!transaction.begin()) {
        qWarning() << "DB: could not open built-in assignment transaction:"
                   << m_db.lastError().text();
        return QString();
    }
    QString id = reservedId;
    if (mappingPreset(reservedId).id.isEmpty()) {
        id = insertMappingPresetMetadata(deviceGroup, QStringLiteral("\u0001builtin"),
                                         QStringLiteral("user"), reservedId);
    }
    if (id.isEmpty() || !upsertMappingAssignmentRow(deviceGroup, targetKind, key, id, gameRowId)) {
        qWarning() << "DB: assignMappingTargetToBuiltin failed:" << m_db.lastError().text();
        return QString();
    }
    if (!transaction.commit()) {
        qWarning() << "DB: built-in assignment transaction commit failed:"
                   << m_db.lastError().text();
        return QString();
    }
    return id;
}
