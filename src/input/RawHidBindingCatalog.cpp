#include "input/RawHidBindingCatalog.h"

#include "input/BindingPattern.h"
#include "input/BindingRuntime.h"
#include "input/ControlId.h"
#include "input/StoredControllerBindings.h"

#include <QSet>

#include <algorithm>

namespace ModernInput {

QStringList persistedRawHidControls(const BindingRuntime& runtime,
                                    const CaptureDatabase* database)
{
    QSet<QString> controls;
    const auto addControls = [&controls](const QStringList& candidates) {
        for (const QString& control : candidates) {
            if (ControlId::isRawHidUsage(control))
                controls.insert(control);
        }
    };

    for (const auto& binding : runtime.effectiveBindings(QStringLiteral("controller"))) {
        if (binding.unbound)
            continue;
        const auto parsed = TriggerSpec::parse(binding.triggerCode);
        if (parsed.ok)
            addControls(parsed.trigger.controls);
    }
    for (const StoredControllerBinding& binding : storedControllerBindings(database))
        addControls(binding.controls);

    QStringList result(controls.cbegin(), controls.cend());
    std::sort(result.begin(), result.end());
    return result;
}

} // namespace ModernInput
