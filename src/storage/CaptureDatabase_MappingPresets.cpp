// Preset metadata and lifecycle for the mapping preset store.
#include "storage/CaptureDatabase.h"
#include "storage/CaptureDatabase_MappingPresetDetail.h"
#include "storage/SqlTransaction.h"

#include <QDebug>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>

// --- Mapping presets (schema v8, docs/mapping-presets.md) ---------------------
//
// Storage contract:
// - A preset's identity is its opaque id; its device group is immutable and an
//   assignment can never cross groups (the composite foreign key enforces it).
// - A stored key never types itself. Every assignment carries its kind, so a
//   durable `controller` target and a `legacy_slot` fingerprint stay different
//   records even when their text looks identical.
// - A game assignment matches on the executable key only; `game_row_id` is a UI
//   join cache with no foreign key, because `GameRowRepair` may merge or delete
//   game rows and a stale id must never attract an assignment.
// - Historical `controller-…` profile keys live in mapping_preset_sources,
//   which is deliberately not an assignment table: strong and weak ids have the
//   same stored shape, so promotion to a durable controller assignment is a
//   runtime decision (cpo-p03) written through promoteMappingPresetSource, which
//   lands the assignment and the `promoted` flag in one transaction.
// - This migration creates the empty, versioned store. Converting existing
//   binding_overrides rows is cpo-p03's job, not this build's.

using MappingPresetStorageDetail::mappingNow;

namespace
{
MappingPreset mappingPresetFromQuery(const QSqlQuery& q)
{
    MappingPreset preset;
    preset.id          = q.value(0).toString();
    preset.deviceGroup = q.value(1).toString();
    preset.name        = q.value(2).toString();
    preset.origin      = q.value(3).toString();
    preset.createdAt   = q.value(4).toString();
    preset.updatedAt   = q.value(5).toString();
    return preset;
}
} // namespace

QString CaptureDatabase::mappingPresetNameKey(const QString& name)
{
    // Contract (docs/mapping-presets.md section 7): names are unique within a
    // device group under trimmed, case-insensitive comparison, so the picker
    // can never show two rows a user cannot tell apart.
    return name.trimmed().toCaseFolded();
}

bool CaptureDatabase::isMappingDeviceGroup(const QString& deviceGroup)
{
    return deviceGroup == QLatin1String("keyboard") || deviceGroup == QLatin1String("controller")
        || deviceGroup == QLatin1String("mouse");
}

QVector<MappingPreset> CaptureDatabase::listMappingPresets(const QString& deviceGroup) const
{
    QVector<MappingPreset> out;
    QSqlQuery q(m_db);
    if (deviceGroup.isEmpty()) {
        q.prepare(QStringLiteral(
            "SELECT id, device_group, name, origin, created_at, updated_at FROM mapping_presets "
            "ORDER BY device_group, name_key"));
    } else {
        q.prepare(QStringLiteral(
            "SELECT id, device_group, name, origin, created_at, updated_at FROM mapping_presets "
            "WHERE device_group = :group ORDER BY name_key"));
        q.bindValue(QStringLiteral(":group"), deviceGroup);
    }
    if (!q.exec()) {
        qWarning() << "DB: listMappingPresets failed:" << q.lastError().text();
        return out;
    }
    while (q.next())
        out.append(mappingPresetFromQuery(q));
    return out;
}

MappingPreset CaptureDatabase::mappingPreset(const QString& presetId) const
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT id, device_group, name, origin, created_at, updated_at FROM mapping_presets "
        "WHERE id = :id"));
    q.bindValue(QStringLiteral(":id"), presetId);
    if (!q.exec()) {
        qWarning() << "DB: mappingPreset failed:" << q.lastError().text();
        return MappingPreset{};
    }
    return q.next() ? mappingPresetFromQuery(q) : MappingPreset{};
}

QString CaptureDatabase::insertMappingPresetMetadata(const QString& deviceGroup, const QString& name,
                                                     const QString& origin,
                                                     const QString& explicitId)
{
    // Runs inside the caller's transaction on purpose: the public create path
    // and the v9 migration must share one normalization + uniqueness rule
    // instead of each owning a second, nested transaction. `explicitId` is the
    // reserved Built-in artifact's identity (cpo-p06); user presets always get
    // a generated opaque id.
    const QString id = explicitId.isEmpty()
        ? QStringLiteral("preset-") + QUuid::createUuid().toString(QUuid::WithoutBraces)
        : explicitId;
    const QString now = mappingNow();
    QSqlQuery insert(m_db);
    insert.prepare(QStringLiteral(
        "INSERT INTO mapping_presets (id, device_group, name, name_key, origin, created_at, updated_at) "
        "VALUES (:id, :group, :name, :key, :origin, :created, :updated)"));
    insert.bindValue(QStringLiteral(":id"), id);
    insert.bindValue(QStringLiteral(":group"), deviceGroup);
    insert.bindValue(QStringLiteral(":name"), name.trimmed());
    insert.bindValue(QStringLiteral(":key"), mappingPresetNameKey(name));
    insert.bindValue(QStringLiteral(":origin"), origin);
    insert.bindValue(QStringLiteral(":created"), now);
    insert.bindValue(QStringLiteral(":updated"), now);
    if (!insert.exec()) {
        qWarning() << "DB: mapping preset metadata insert failed:" << insert.lastError().text();
        return QString();
    }
    return id;
}

QString CaptureDatabase::uniqueMigrationPresetName(const QString& deviceGroup,
                                                   const QString& base) const
{
    // Deterministic and collision-safe (section 6 review, edge case G): a v8
    // database may already hold a user preset whose name collides with a
    // generated one. The user's row is never renamed or overwritten; the
    // migration takes the next free deterministic suffix.
    QSet<QString> taken;
    for (const MappingPreset& preset : listMappingPresets(deviceGroup))
        taken.insert(mappingPresetNameKey(preset.name));
    if (!taken.contains(mappingPresetNameKey(base)))
        return base;
    for (int suffix = 2; suffix < 1000; ++suffix) {
        const QString candidate = QStringLiteral("%1 (%2)").arg(base).arg(suffix);
        if (!taken.contains(mappingPresetNameKey(candidate)))
            return candidate;
    }
    return base + QStringLiteral(" (")
        + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8) + QLatin1Char(')');
}

QString CaptureDatabase::createMappingPreset(const QString& deviceGroup, const QString& name,
                                             const QVector<MappingPresetRow>& rows,
                                             const QString& origin)
{
    if (!isMappingDeviceGroup(deviceGroup))
        return QString();
    if (name.trimmed().isEmpty() || mappingPresetNameKey(name).isEmpty())
        return QString();
    // The reserved Built-in sentinel is not a name a user can create or copy.
    if (isReservedMappingPresetName(name))
        return QString();
    if (origin != QLatin1String("user") && origin != QLatin1String("migration"))
        return QString();
    if (!isValidPresetContent(deviceGroup, rows))
        return QString();

    SqlTransaction transaction(m_db);
    if (!transaction.begin()) {
        qWarning() << "DB: could not open mapping preset transaction:" << m_db.lastError().text();
        return QString();
    }
    const QString id = insertMappingPresetMetadata(deviceGroup, name, origin);
    if (id.isEmpty()) {
        qWarning() << "DB: createMappingPreset failed:" << m_db.lastError().text();
        return QString();
    }
    if (!insertMappingPresetRows(id, rows)) {
        return QString();
    }
    if (!transaction.commit()) {
        qWarning() << "DB: mapping preset transaction commit failed:" << m_db.lastError().text();
        return QString();
    }
    return id;
}

QString CaptureDatabase::builtinMappingPresetId(const QString& deviceGroup)
{
    // ------------------------------------------------------------------ cpo-p06
    // A reserved IDENTITY, not a name and not an origin value: `origin` is
    // constrained to user|migration by the schema, and a name would be
    // user-visible, translatable and collidable. User preset ids are always
    // `preset-<uuid>`, so this namespace cannot collide with them.
    if (!isMappingDeviceGroup(deviceGroup))
        return QString();
    return QStringLiteral("builtin-") + deviceGroup;
}

bool CaptureDatabase::isBuiltinMappingPresetId(const QString& presetId)
{
    return presetId == QStringLiteral("builtin-keyboard")
        || presetId == QStringLiteral("builtin-controller")
        || presetId == QStringLiteral("builtin-mouse");
}

bool CaptureDatabase::isReservedMappingPresetName(const QString& name)
{
    // The artifact's stored name is a sentinel in a namespace no user input can
    // produce (a leading control character). Nothing ever infers "builtin" from
    // a translated or user-visible label; the id is the only marker.
    return mappingPresetNameKey(name).startsWith(QChar(0x01));
}

QString CaptureDatabase::ensureBuiltinMappingPreset(const QString& deviceGroup)
{
    const QString reservedId = builtinMappingPresetId(deviceGroup);
    if (reservedId.isEmpty())
        return QString();
    if (!mappingPreset(reservedId).id.isEmpty())
        return reservedId;
    SqlTransaction transaction(m_db);
    if (!transaction.begin()) {
        qWarning() << "DB: could not open built-in preset transaction:"
                   << m_db.lastError().text();
        return QString();
    }
    const QString id = insertMappingPresetMetadata(
        deviceGroup, QStringLiteral("\u0001builtin"), QStringLiteral("user"), reservedId);
    if (id.isEmpty() || !transaction.commit()) {
        qWarning() << "DB: ensureBuiltinMappingPreset failed:" << m_db.lastError().text();
        return QString();
    }
    return id;
}

bool CaptureDatabase::renameMappingPreset(const QString& presetId, const QString& name)
{
    if (presetId.isEmpty() || name.trimmed().isEmpty() || mappingPresetNameKey(name).isEmpty())
        return false;
    // The reserved Built-in artifact keeps its identity and its sentinel name:
    // normal CRUD can neither rename it nor steal its name (cpo-p06).
    if (isBuiltinMappingPresetId(presetId) || isReservedMappingPresetName(name))
        return false;

    SqlTransaction transaction(m_db);
    if (!transaction.begin()) {
        qWarning() << "DB: could not open mapping preset transaction:" << m_db.lastError().text();
        return false;
    }
    QSqlQuery update(m_db);
    update.prepare(QStringLiteral(
        "UPDATE mapping_presets SET name = :name, name_key = :key, updated_at = :updated "
        "WHERE id = :id"));
    update.bindValue(QStringLiteral(":name"), name.trimmed());
    update.bindValue(QStringLiteral(":key"), mappingPresetNameKey(name));
    update.bindValue(QStringLiteral(":updated"), mappingNow());
    update.bindValue(QStringLiteral(":id"), presetId);
    const bool ok = update.exec() && update.numRowsAffected() == 1;
    if (!ok) {
        qWarning() << "DB: renameMappingPreset failed:" << update.lastError().text();
        return false;
    }
    if (!transaction.commit()) {
        qWarning() << "DB: renameMappingPreset commit failed:" << m_db.lastError().text();
        return false;
    }
    return true;
}

int CaptureDatabase::mappingPresetReferenceCount(const QString& presetId) const
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT (SELECT COUNT(*) FROM mapping_assignments WHERE preset_id = :id) "
        "+ (SELECT COUNT(*) FROM mapping_preset_sources WHERE converted_preset_id = :id)"));
    q.bindValue(QStringLiteral(":id"), presetId);
    if (!q.exec()) {
        qWarning() << "DB: mappingPresetReferenceCount failed:" << q.lastError().text();
        return 0;
    }
    return q.next() ? q.value(0).toInt() : 0;
}

bool CaptureDatabase::deleteMappingPreset(const QString& presetId)
{
    if (presetId.isEmpty() || mappingPreset(presetId).id.isEmpty())
        return false;
    // A referenced preset is refused, never half-deleted: every target either
    // keeps pointing at an existing preset or the delete simply does not happen.
    if (mappingPresetReferenceCount(presetId) > 0)
        return false;
    // The reserved Built-in artifact is not deletable through normal CRUD; the
    // assignment must first move away, and the artifact then stays reusable.
    if (isBuiltinMappingPresetId(presetId))
        return false;

    SqlTransaction transaction(m_db);
    if (!transaction.begin()) {
        qWarning() << "DB: could not open mapping preset transaction:" << m_db.lastError().text();
        return false;
    }
    QSqlQuery remove(m_db);
    remove.prepare(QStringLiteral("DELETE FROM mapping_presets WHERE id = :id"));
    remove.bindValue(QStringLiteral(":id"), presetId);
    if (!remove.exec() || remove.numRowsAffected() != 1) {
        qWarning() << "DB: deleteMappingPreset failed:" << remove.lastError().text();
        return false;
    }
    if (!transaction.commit()) {
        qWarning() << "DB: deleteMappingPreset commit failed:" << m_db.lastError().text();
        return false;
    }
    return true;
}

bool CaptureDatabase::deleteMappingPresetAndReassign(const QString& presetId,
                                                     const QString& keepPresetId)
{
    if (presetId.isEmpty() || keepPresetId.isEmpty() || presetId == keepPresetId)
        return false;
    // Neither side may be the reserved artifact: it is never a delete victim
    // and never the "reassign onto" leftover of a delete (cpo-p06).
    if (isBuiltinMappingPresetId(presetId) || isBuiltinMappingPresetId(keepPresetId))
        return false;
    const MappingPreset victim = mappingPreset(presetId);
    const MappingPreset keep = mappingPreset(keepPresetId);
    if (victim.id.isEmpty() || keep.id.isEmpty() || victim.deviceGroup != keep.deviceGroup)
        return false;

    SqlTransaction transaction(m_db);
    if (!transaction.begin()) {
        qWarning() << "DB: could not open mapping preset transaction:" << m_db.lastError().text();
        return false;
    }
    // A migration source is recovery evidence for one specific historical key;
    // it cannot be "reassigned" to another content, so it refuses the delete.
    QSqlQuery sources(m_db);
    sources.prepare(QStringLiteral(
        "SELECT COUNT(*) FROM mapping_preset_sources WHERE converted_preset_id = :id"));
    sources.bindValue(QStringLiteral(":id"), presetId);
    if (!sources.exec() || !sources.next() || sources.value(0).toInt() > 0) {
        return false;
    }
    QSqlQuery move(m_db);
    move.prepare(QStringLiteral(
        "UPDATE mapping_assignments SET preset_id = :keep, updated_at = :now "
        "WHERE preset_id = :victim"));
    move.bindValue(QStringLiteral(":keep"), keepPresetId);
    move.bindValue(QStringLiteral(":now"), mappingNow());
    move.bindValue(QStringLiteral(":victim"), presetId);
    if (!move.exec()) {
        qWarning() << "DB: reassigning mapping targets failed:" << move.lastError().text();
        return false;
    }
    QSqlQuery remove(m_db);
    remove.prepare(QStringLiteral("DELETE FROM mapping_presets WHERE id = :id"));
    remove.bindValue(QStringLiteral(":id"), presetId);
    if (!remove.exec() || remove.numRowsAffected() != 1) {
        qWarning() << "DB: deleteMappingPresetAndReassign failed:" << remove.lastError().text();
        return false;
    }
    if (!transaction.commit()) {
        qWarning() << "DB: mapping preset transaction commit failed:" << m_db.lastError().text();
        return false;
    }
    return true;
}
