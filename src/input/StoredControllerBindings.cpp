#include "input/StoredControllerBindings.h"

#include "input/BindingPattern.h"
#include "storage/CaptureDatabase.h"

namespace ModernInput {

QVector<StoredControllerBinding> storedControllerBindings(const CaptureDatabase* database)
{
    QVector<StoredControllerBinding> result;
    if (!database)
        return result;
    const auto add = [&result](const auto& row) {
        if (row.unbound)
            return;
        const auto parsed = TriggerSpec::parse(row.triggerCode);
        if (parsed.ok)
            result.append({row.actionId, row.slot, parsed.trigger.controls});
    };

    const QString group = QStringLiteral("controller");
    for (const BindingOverrideRow& row : database->listBindingOverrides()) {
        if (row.deviceGroup == group)
            add(row);
    }
    for (const MappingPreset& preset : database->listMappingPresets(group)) {
        for (const MappingPresetRow& row : database->mappingPresetRows(preset.id))
            add(row);
    }
    return result;
}

} // namespace ModernInput
