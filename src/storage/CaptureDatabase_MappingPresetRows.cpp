// Content validation and row storage for mapping presets.
#include "storage/CaptureDatabase.h"
#include "storage/CaptureDatabase_MappingPresetDetail.h"
#include "storage/SqlTransaction.h"
#include "input/BindingPattern.h"

#include <QDebug>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

using MappingPresetStorageDetail::mappingNow;

bool CaptureDatabase::isValidMappingPresetRow(const QString& deviceGroup,
                                              const MappingPresetRow& row)
{
    if (row.actionId.trimmed().isEmpty())
        return false;
    if (row.slot < 1 || row.slot > 2)
        return false;
    if (row.holdMs < 0)
        return false;
    // A row is either one explicit trigger or an explicit "no trigger" — a
    // leftover code on an unbound row would make the intent ambiguous.
    if (row.unbound) {
        if (!row.triggerCode.isEmpty())
            return false;
        // No trigger to recognize, but the gesture still has to be one the
        // runtime understands.
        return GestureSpec::parse(row.activation, row.tapCount, row.holdMs).ok;
    }
    if (row.triggerCode.isEmpty())
        return false;
    // Bound rows go through the same parse boundary the runtime binding model
    // uses, so storage can never accept a row BindingPattern would call
    // malformed (press with a hold duration, a chord outside the controller
    // group, a chord layered with a non-press gesture, ...).
    return BindingPattern::parse(deviceGroup, row.triggerCode, row.activation,
                                 row.tapCount, row.holdMs).ok;
}

bool CaptureDatabase::isValidPresetContent(const QString& deviceGroup,
                                           const QVector<MappingPresetRow>& rows)
{
    QSet<QString> seen;
    for (const MappingPresetRow& row : rows) {
        if (!isValidMappingPresetRow(deviceGroup, row))
            return false;
        const QString key = row.actionId + QLatin1Char('\n') + QString::number(row.slot);
        if (seen.contains(key))
            return false;
        seen.insert(key);
    }
    return true;
}

bool CaptureDatabase::insertMappingPresetRows(const QString& presetId,
                                              const QVector<MappingPresetRow>& rows)
{
    for (const MappingPresetRow& row : rows) {
        QSqlQuery q(m_db);
        q.prepare(QStringLiteral(
            "INSERT INTO mapping_preset_rows "
            "(preset_id, action_id, slot, trigger_code, activation, hold_ms, unbound, tap_count) "
            "VALUES (:preset, :action, :slot, :trigger, :activation, :hold, :unbound, :taps)"));
        q.bindValue(QStringLiteral(":preset"), presetId);
        q.bindValue(QStringLiteral(":action"), row.actionId);
        q.bindValue(QStringLiteral(":slot"), row.slot);
        q.bindValue(QStringLiteral(":trigger"), row.triggerCode.isEmpty() ? QVariant()
                                                                         : row.triggerCode);
        q.bindValue(QStringLiteral(":activation"), row.activation);
        q.bindValue(QStringLiteral(":hold"), row.holdMs > 0 ? QVariant(row.holdMs) : QVariant());
        q.bindValue(QStringLiteral(":unbound"), row.unbound ? 1 : 0);
        q.bindValue(QStringLiteral(":taps"), row.tapCount);
        if (!q.exec()) {
            qWarning() << "DB: mapping preset row insert failed:" << q.lastError().text();
            return false;
        }
    }
    return true;
}

bool CaptureDatabase::replaceMappingPresetRows(const QString& presetId,
                                               const QVector<MappingPresetRow>& rows)
{
    if (presetId.isEmpty())
        return false;
    // The Built-in artifact is an explicit EMPTY winner: filling it would turn
    // "built-in defaults" into a second, invisible user preset (cpo-p06).
    if (isBuiltinMappingPresetId(presetId))
        return false;
    const MappingPreset preset = mappingPreset(presetId);
    if (preset.id.isEmpty())
        return false;
    for (const MappingPresetRow& row : rows) {
        if (!isValidMappingPresetRow(preset.deviceGroup, row))
            return false;
    }
    // Replacing is a whole-set operation: the stored set always equals `rows`.
    // Duplicates would violate the primary key halfway through, so they are a
    // rejected input, not a silent last-one-wins.
    QSet<QString> seen;
    for (const MappingPresetRow& row : rows) {
        const QString key = row.actionId + QLatin1Char('\n') + QString::number(row.slot);
        if (seen.contains(key))
            return false;
        seen.insert(key);
    }

    SqlTransaction transaction(m_db);
    if (!transaction.begin()) {
        qWarning() << "DB: could not open mapping preset transaction:" << m_db.lastError().text();
        return false;
    }
    QSqlQuery remove(m_db);
    remove.prepare(QStringLiteral("DELETE FROM mapping_preset_rows WHERE preset_id = :id"));
    remove.bindValue(QStringLiteral(":id"), presetId);
    QSqlQuery touch(m_db);
    touch.prepare(QStringLiteral("UPDATE mapping_presets SET updated_at = :now WHERE id = :id"));
    touch.bindValue(QStringLiteral(":now"), mappingNow());
    touch.bindValue(QStringLiteral(":id"), presetId);
    if (!remove.exec()) {
        qWarning() << "DB: replaceMappingPresetRows failed:" << remove.lastError().text();
        return false;
    }
    // The metadata touch doubles as the existence check: exactly one row has to
    // be updated, so a preset that vanished mid-call is a failure even when the
    // replacement set is empty (zero rows deleted, zero inserted).
    if (!touch.exec() || touch.numRowsAffected() != 1) {
        qWarning() << "DB: replaceMappingPresetRows on a missing preset:" << presetId;
        return false;
    }
    if (!insertMappingPresetRows(presetId, rows)) {
        return false;
    }
    if (!transaction.commit()) {
        qWarning() << "DB: mapping preset transaction commit failed:" << m_db.lastError().text();
        return false;
    }
    return true;
}

QVector<MappingPresetRow> CaptureDatabase::mappingPresetRows(const QString& presetId) const
{
    QVector<MappingPresetRow> out;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "SELECT action_id, slot, trigger_code, activation, hold_ms, unbound, tap_count "
        "FROM mapping_preset_rows WHERE preset_id = :id ORDER BY action_id, slot"));
    q.bindValue(QStringLiteral(":id"), presetId);
    if (!q.exec()) {
        qWarning() << "DB: mappingPresetRows failed:" << q.lastError().text();
        return out;
    }
    while (q.next()) {
        MappingPresetRow row;
        row.actionId     = q.value(0).toString();
        row.slot         = q.value(1).toInt();
        row.triggerCode  = q.value(2).toString();
        row.activation   = q.value(3).toString();
        row.holdMs       = q.value(4).isNull() ? 0 : q.value(4).toInt();
        row.unbound      = q.value(5).toInt() != 0;
        row.tapCount     = q.value(6).isNull() ? 1 : q.value(6).toInt();
        out.append(row);
    }
    return out;
}
