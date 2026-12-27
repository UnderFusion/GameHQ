#include "input/BindingEditorModel.h"
#include "input/BindingEditorModelInternal.h"

#include "input/ActionCatalog.h"
#include "input/BindingRelation.h"
#include "input/BindingRuntime.h"
#include "input/ControllerIdentity.h"
#include "localization/NativeText.h"
#include "storage/CaptureDatabase.h"

#include <QHash>
#include <QLocale>
#include <QSet>
#include <QVariantMap>
#include <utility>

using BindingEditorInternal::noticeSeverity;

namespace {
QString slotKey(const QString& actionId, int slot)
{
    return actionId + QLatin1Char('#') + QString::number(slot);
}

bool sameBindingValue(const BindingResolver::Binding& left,
                      const BindingResolver::Binding& right)
{
    return left.triggerCode == right.triggerCode
        && left.activation == right.activation
        && left.holdMs == right.holdMs
        && left.tapCount == right.tapCount;
}

QString slotChangeState(const BindingResolver::Binding* baseline,
                        const BindingResolver::Binding* effective,
                        const BindingOverrideRow* local)
{
    if (!local)
        return QStringLiteral("default");
    const bool hadBaseline = baseline && !baseline->triggerCode.isEmpty();
    const bool isAssigned = effective && !effective->triggerCode.isEmpty();
    if (hadBaseline && (local->unbound || !isAssigned))
        return QStringLiteral("removed");
    if (!hadBaseline && isAssigned)
        return QStringLiteral("added");
    if (hadBaseline && isAssigned && !sameBindingValue(*baseline, *effective))
        return QStringLiteral("modified");
    return QStringLiteral("default");
}

QString statusLabel(const QString& state)
{
    if (state == QLatin1String("added")) {
        //: Binding-editor status for a newly assigned shortcut.
        //% "Added"
        return NativeText::get(QT_TRID_NOOP("gamehq.input.model.status.added"), "Added");
    }
    if (state == QLatin1String("modified")) {
        //: Binding-editor status for a changed shortcut.
        //% "Modified"
        return NativeText::get(QT_TRID_NOOP("gamehq.input.model.status.modified"), "Modified");
    }
    if (state == QLatin1String("removed")) {
        //: Binding-editor status for a removed shortcut.
        //% "Removed"
        return NativeText::get(QT_TRID_NOOP("gamehq.input.model.status.removed"), "Removed");
    }
    return {};
}
}

BindingEditorModel::BindingEditorModel(CaptureDatabase* database, BindingRuntime* runtime,
                                       std::function<void()> reloadRuntime, QObject* parent)
    : QObject(parent)
    , m_database(database)
    , m_runtime(runtime)
    , m_reloadRuntime(std::move(reloadRuntime))
{
    refreshLastFiredAction();
}

void BindingEditorModel::setDeviceGroup(const QString& group)
{
    if (group != QLatin1String("controller") && group != QLatin1String("keyboard")
        && group != QLatin1String("mouse"))
        return;
    if (m_deviceGroup == group)
        return;
    cancelCapture();
    m_deviceGroup = group;
    emit deviceGroupChanged();
    invalidateRows();
}

void BindingEditorModel::setControllerSpecific(bool specific)
{
    specific = specific && controllerSpecificAvailable();
    if (m_controllerSpecific == specific)
        return;
    cancelCapture();
    m_controllerSpecific = specific;
    emit controllerSpecificChanged();
    invalidateRows();
}

QString BindingEditorModel::selectedProfile() const
{
    return m_deviceGroup == QLatin1String("controller") && m_controllerSpecific
        ? m_controller.fingerprint : QString();
}

BindingEditorModel::EditSource BindingEditorModel::editSource(
    const QString& deviceGroup, const QString& deviceProfile) const
{
    // Only the preset write path has a preset to show; legacy harnesses keep
    // the runtime view their override rows feed.
    if (!m_presetSink || !m_editSourceProvider || deviceGroup != m_deviceGroup)
        return {};
    return m_editSourceProvider(deviceGroup, deviceProfile);
}

QVector<BindingResolver::Binding> BindingEditorModel::editedBindings(
    const QString& deviceGroup, const QString& deviceProfile) const
{
    const EditSource source = editSource(deviceGroup, deviceProfile);
    if (source.presetId.isEmpty())
        return m_runtime->effectiveBindings(deviceGroup, deviceProfile);
    // The same construction the mapping switch installs for a serving preset
    // (InputEngine::planMappingChain), so an assigned preset reads identically.
    return BindingResolver::chainTableFromRows(BindingResolver::defaultBindings(), deviceGroup,
                                               deviceProfile, source.rows);
}

BindingResolver::Gesture BindingEditorModel::editedGesture(
    const QString& deviceGroup, const QString& deviceProfile,
    const QString& actionId, int slot) const
{
    const EditSource source = editSource(deviceGroup, deviceProfile);
    if (source.presetId.isEmpty())
        return m_runtime->inheritedGesture(deviceGroup, deviceProfile, actionId, slot);

    // BindingResolver::inheritedGesture()'s order, read from the open preset:
    // the slot's own row (an unbound one keeps its gesture; the pre-0.7.3
    // press/0 clear sentinel carries none), the slot default, a live sibling
    // slot, then the action's default semantics.
    for (const MappingPresetRow& row : source.rows) {
        if (row.actionId != actionId || row.slot != slot)
            continue;
        if (!(row.unbound && row.activation == QLatin1String("press") && row.holdMs == 0))
            return {row.activation, row.holdMs, row.tapCount};
        break;
    }
    const QVector<BindingResolver::Binding> defaults = BindingResolver::defaultBindings();
    for (const auto& binding : defaults) {
        if (binding.deviceGroup == deviceGroup && binding.actionId == actionId
            && binding.slot == slot)
            return {binding.activation, binding.holdMs, binding.tapCount};
    }
    const BindingResolver::Binding* sibling = nullptr;
    const QVector<BindingResolver::Binding> table = editedBindings(deviceGroup, deviceProfile);
    for (const auto& binding : table) {
        if (binding.actionId != actionId || binding.slot == slot)
            continue;
        if (!sibling || binding.slot < sibling->slot)
            sibling = &binding;
    }
    if (sibling)
        return {sibling->activation, sibling->holdMs, sibling->tapCount};
    for (const auto& binding : defaults) {
        if (binding.deviceGroup == deviceGroup && binding.actionId == actionId)
            return {binding.activation, binding.holdMs, binding.tapCount};
    }
    for (const auto& binding : defaults) {
        if (binding.actionId == actionId)
            return {binding.activation, binding.holdMs, binding.tapCount};
    }
    return {};
}

bool BindingEditorModel::editTargetIsLive() const
{
    const EditSource source = editSource(m_deviceGroup, selectedProfile());
    return source.presetId.isEmpty() || source.live;
}

QString BindingEditorModel::scopeLabel(ActionCatalog::Scope scope)
{
    switch (scope) {
    case ActionCatalog::Scope::Global:
        //: Scope label for shortcuts that work everywhere.
        //% "Global"
        return NativeText::get(QT_TRID_NOOP("gamehq.input.model.scope.global"), "Global");
    case ActionCatalog::Scope::Overlay:
        //: Scope label for shortcuts that work in the in-game overlay.
        //% "Overlay"
        return NativeText::get(QT_TRID_NOOP("gamehq.input.model.scope.overlay"), "Overlay");
    case ActionCatalog::Scope::Desktop:
        //: Scope label for shortcuts that work in the desktop gallery.
        //% "Gallery"
        return NativeText::get(QT_TRID_NOOP("gamehq.input.model.scope.gallery"), "Gallery");
    case ActionCatalog::Scope::Playback:
        //: Scope label for shortcuts that work during clip playback.
        //% "Playback"
        return NativeText::get(QT_TRID_NOOP("gamehq.input.model.scope.playback"), "Playback");
    }
    return {};
}

QString BindingEditorModel::formatTrigger(const BindingResolver::Binding& binding) const
{
    if (binding.triggerCode.isEmpty())
        return {};
    const TriggerSpec trigger = binding.trigger();
    if (m_deviceGroup == QLatin1String("controller"))
        return trigger.label(m_controller.family);
    return controlLabel(trigger.firstControl());
}

QVariantMap BindingEditorModel::keyboardShortcuts() const
{
    QHash<QString, QString> bySlot;
    for (const auto& binding : m_runtime->effectiveBindings(QStringLiteral("keyboard"), {}))
        bySlot.insert(slotKey(binding.actionId, binding.slot), binding.triggerCode);
    QVariantMap shortcuts;
    for (const auto& action : ActionCatalog::all()) {
        QStringList keys{bySlot.value(slotKey(action.id, 1)), bySlot.value(slotKey(action.id, 2))};
        keys.removeAll(QString());
        if (!keys.isEmpty())
            shortcuts.insert(action.id, keys.join(QStringLiteral(" / ")));
    }
    return shortcuts;
}

QString BindingEditorModel::formatBinding(const BindingResolver::Binding& binding) const
{
    if (binding.triggerCode.isEmpty())
        //: Binding-editor value for an empty shortcut slot.
        //% "Unassigned"
        return NativeText::get(QT_TRID_NOOP("gamehq.input.model.unassigned"), "Unassigned");
    QString label = formatTrigger(binding);
    const GestureSpec gesture = binding.gesture();
    if (gesture.kind != GestureSpec::Kind::Press)
        label += QStringLiteral(" · %1").arg(formatEffectiveGesture(gesture));
    return label;
}

QString BindingEditorModel::formatGestureBadge(const BindingResolver::Binding& binding) const
{
    if (binding.trigger().isChord())
        //: Binding-editor badge for a two-button shortcut.
        //% "Combination"
        return NativeText::get(QT_TRID_NOOP("gamehq.input.model.combination"), "Combination");
    return formatEffectiveGesture(binding.gesture());
}

QString BindingEditorModel::formatEffectiveGesture(const GestureSpec& gesture) const
{
    if (gesture.kind == GestureSpec::Kind::Hold) {
        const int holdMs = gesture.holdMs > 0 ? gesture.holdMs : m_runtime->timing().defaultHoldMs;
        if (holdMs <= 0)
            //: Binding-editor badge for a hold shortcut using the default duration.
            //% "Hold · Default"
            return NativeText::get(QT_TRID_NOOP("gamehq.input.model.hold_default"),
                                   "Hold · Default");
        const int precision = holdMs % 1000 == 0 ? 0 : holdMs % 100 == 0 ? 1 : holdMs % 10 == 0 ? 2 : 3;
        //: Binding-editor badge for a hold shortcut. %1 is a duration number.
        //% "Hold · %1 s"
        return NativeText::get(QT_TRID_NOOP("gamehq.input.model.hold_seconds"),
                               "Hold · %1 s")
            .arg(holdMs / 1000.0, 0, 'f', precision);
    }
    return gesture.label();
}

void BindingEditorModel::setPageOpen(bool open)
{
    if (m_pageOpen == open)
        return;
    m_pageOpen = open;
    emit pageOpenChanged();
    if (m_pageOpen && std::exchange(m_rowsChangePending, false))
        emit rowsChanged();
}

void BindingEditorModel::invalidateRows()
{
    m_rowsStale = true;
    if (m_pageOpen)
        emit rowsChanged();
    else
        m_rowsChangePending = true;
}

QVariantList BindingEditorModel::rows() const
{
    if (m_rowsStale) {
        m_rows = buildRows();
        m_rowsStale = false;
    }
    return m_rows;
}

QVariantList BindingEditorModel::buildRows() const
{
    const QString profile = selectedProfile();
    const EditSource source = editSource(m_deviceGroup, profile);
    const bool presetOpen = !source.presetId.isEmpty();
    QHash<QString, BindingResolver::Binding> bindings;
    for (const auto& binding : editedBindings(m_deviceGroup, profile))
        bindings.insert(slotKey(binding.actionId, binding.slot), binding);

    // An open preset is compared with the built-in defaults it is layered on,
    // and its own rows are the "local" changes, so Revert / Restore / Restore
    // defaults work on a preset's customizations. Without a preset the legacy
    // override rows keep that role.
    QHash<QString, BindingResolver::Binding> baselines;
    const QVector<BindingResolver::Binding> baselineTable = presetOpen
        ? BindingResolver::chainTableFromRows(BindingResolver::defaultBindings(), m_deviceGroup,
                                              profile, {})
        : m_runtime->baselineBindings(m_deviceGroup, profile);
    for (const auto& binding : baselineTable)
        baselines.insert(slotKey(binding.actionId, binding.slot), binding);

    QHash<QString, BindingOverrideRow> localOverrides;
    if (presetOpen) {
        for (const MappingPresetRow& row : source.rows) {
            localOverrides.insert(slotKey(row.actionId, row.slot),
                                  BindingOverrideRow{m_deviceGroup, profile, row.actionId,
                                                     row.slot, row.triggerCode, row.activation,
                                                     row.holdMs, row.unbound, row.tapCount});
        }
    } else {
        for (const BindingOverrideRow& row : m_database->listBindingOverrides()) {
            if (row.deviceGroup == m_deviceGroup && row.deviceProfile == profile)
                localOverrides.insert(slotKey(row.actionId, row.slot), row);
        }
    }

    QVariantList next;
    for (const auto& action : ActionCatalog::all()) {
        QVariantMap row;
        row.insert(QStringLiteral("actionId"), action.id);
        row.insert(QStringLiteral("label"), action.label);
        row.insert(QStringLiteral("description"), action.description);
        row.insert(QStringLiteral("scope"), scopeLabel(action.scope));
        row.insert(QStringLiteral("bindable"), action.bindable);
        bool actionModified = false;
        for (int slot = 1; slot <= 2; ++slot) {
            const QString key = slotKey(action.id, slot);
            const auto binding = bindings.value(key);
            const auto baselineIt = baselines.constFind(key);
            const auto localIt = localOverrides.constFind(key);
            const BindingResolver::Binding* baseline = baselineIt == baselines.cend()
                ? nullptr : &baselineIt.value();
            const BindingOverrideRow* local = localIt == localOverrides.cend()
                ? nullptr : &localIt.value();
            const QString prefix = slot == 1 ? QStringLiteral("primary")
                                             : QStringLiteral("secondary");
            const bool assigned = !binding.actionId.isEmpty();
            const QString changeState = slotChangeState(
                baseline, assigned ? &binding : nullptr, local);
            actionModified = actionModified || changeState != QLatin1String("default");
            row.insert(prefix, assigned ? formatBinding(binding)
                                        : NativeText::get(
                                              //: Binding-editor value for an empty shortcut slot.
                                              //% "Unassigned"
                                              QT_TRID_NOOP("gamehq.input.model.unassigned"),
                                              "Unassigned"));
            row.insert(prefix + QStringLiteral("Assigned"), assigned);
            row.insert(prefix + QStringLiteral("Trigger"),
                       assigned ? formatTrigger(binding) : QString());
            row.insert(prefix + QStringLiteral("Gesture"),
                       assigned ? formatGestureBadge(binding) : QString());
            row.insert(prefix + QStringLiteral("ChangeState"), changeState);
            row.insert(prefix + QStringLiteral("StatusLabel"), statusLabel(changeState));
        }
        row.insert(QStringLiteral("modified"), actionModified);
        next.append(row);
    }
    return next;
}

void BindingEditorModel::retranslate()
{
    invalidateRows();
    if (m_captureActive && !m_editorOpen)
        refreshCapturePrompt();
    refreshLastFiredAction();
    if (m_editorOpen) {
        if (const auto* action = ActionCatalog::find(m_editorActionId)) {
            m_editorActionLabel = action->label;
            m_editorScopeLabel = scopeLabel(action->scope);
        }
        refreshEditorNotice();
        emit editorChanged();
    }
}

void BindingEditorModel::beginCapture(const QString& actionId, int slot)
{
    const auto* action = ActionCatalog::find(actionId);
    if (!action || !action->bindable || slot < 1 || slot > 2)
        return;
    m_captureActionId = actionId;
    m_captureSlot = slot;
    m_captureActive = true;
    refreshCapturePrompt();
    emit captureChanged();
}

void BindingEditorModel::refreshCapturePrompt()
{
    const auto* action = ActionCatalog::find(m_captureActionId);
    if (!m_captureActive || !action) {
        m_capturePrompt.clear();
        return;
    }
    if (m_deviceGroup == QLatin1String("controller")) {
        const BindingResolver::Gesture gesture =
            editedGesture(m_deviceGroup, selectedProfile(), m_captureActionId, m_captureSlot);
        m_capturePrompt = NativeText::get(
            //: Binding-capture prompt. %1 is an action, %2 a slot number, %3 a gesture.
            //% "Press a controller button for %1 · Slot %2 · %3"
            QT_TRID_NOOP("gamehq.input.model.capture.controller"),
            "Press a controller button for %1 · Slot %2 · %3")
            .arg(action->label).arg(m_captureSlot).arg(formatEffectiveGesture(gesture.spec()));
    } else if (m_deviceGroup == QLatin1String("keyboard")) {
        m_capturePrompt = NativeText::get(
            //: Keyboard binding-capture prompt. %1 is an action and %2 a slot number.
            //% "Press a key or shortcut for %1 · Slot %2"
            QT_TRID_NOOP("gamehq.input.model.capture.keyboard"),
            "Press a key or shortcut for %1 · Slot %2")
            .arg(action->label).arg(m_captureSlot);
    } else {
        m_capturePrompt = NativeText::get(
            //: Mouse binding-capture prompt. %1 is an action and %2 a slot number.
            //% "Press the middle, Back, or Forward mouse button for %1 · Slot %2"
            QT_TRID_NOOP("gamehq.input.model.capture.mouse"),
            "Press the middle, Back, or Forward mouse button for %1 · Slot %2")
            .arg(action->label).arg(m_captureSlot);
    }
}

void BindingEditorModel::cancelCapture()
{
    if (!m_captureActive)
        return;
    m_captureActive = false;
    m_captureActionId.clear();
    m_capturePrompt.clear();
    emit captureChanged();
}

void BindingEditorModel::setRelationNotice(const QString& kindId, const QString& text)
{
    // Three distinct failures, three kinds — they are never the same problem:
    // unsupported_input  = the controller/backend cannot expose this control;
    // hotkey_unavailable = Windows or another app owns the chord;
    // persistence_error  = the write itself failed.
    // All three populate validationError so QML can style them as errors
    // without parsing the message.
    const bool blocking = kindId == QLatin1String("unsupported_input")
                       || kindId == QLatin1String("hotkey_unavailable")
                       || kindId == QLatin1String("persistence_error");
    const QString error = blocking ? text : QString();
    if (m_relationKind == kindId && m_relationNotice == text && m_validationError == error)
        return;
    m_relationKind = kindId;
    m_relationNotice = text;
    m_validationError = error;
    emit relationNoticeChanged();
}

void BindingEditorModel::reportUnsupportedInput(const QString& displayLabel)
{
    setRelationNotice(QStringLiteral("unsupported_input"),
                      displayLabel.isEmpty()
                          ? QStringLiteral("This controller button is not exposed by the active input backend.")
                          : QStringLiteral("%1 is not exposed by the active input backend.")
                                .arg(displayLabel));
}

void BindingEditorModel::dismissRelationNotice()
{
    setRelationNotice(QStringLiteral("none"), {});
}

bool BindingEditorModel::conversionCanApply(
    const BindingResolver::Binding& target,
    const BindingResolver::Binding& press,
    const QVector<BindingResolver::Binding>& effective,
    BindingResolver::Binding* converted) const
{
    const GestureSpec targetGesture = target.gesture();
    if (press.gesture().kind != GestureSpec::Kind::Press || isGlobalHotkey(press))
        return false;
    if (targetGesture.kind != GestureSpec::Kind::Hold
        && !(targetGesture.kind == GestureSpec::Kind::Tap && targetGesture.tapCount >= 2))
        return false;

    BindingResolver::Binding candidate = press;
    candidate.deviceProfile = target.deviceProfile;
    candidate.activation = QStringLiteral("tap");
    candidate.tapCount = 1;
    candidate.holdMs = 0;

    if (BindingRelation::classify(candidate, target) == BindingRelation::Kind::HardConflict)
        return false;
    for (const auto& binding : effective) {
        if ((binding.actionId == press.actionId && binding.slot == press.slot)
            || (binding.actionId == target.actionId && binding.slot == target.slot))
            continue;
        if (BindingRelation::classify(candidate, binding) == BindingRelation::Kind::HardConflict)
            return false;
    }
    if (converted)
        *converted = candidate;
    return true;
}

BindingEditorModel::PendingChange BindingEditorModel::pendingChangeFor(
    const BindingResolver::Binding& target) const
{
    PendingChange change;
    change.target = target;
    const EditSource source = editSource(target.deviceGroup, target.deviceProfile);
    change.presetId = source.presetId;
    change.live = source.presetId.isEmpty() || source.live;
    const auto effective = editedBindings(target.deviceGroup, target.deviceProfile);
    for (const auto& binding : effective) {
        if (binding.actionId == target.actionId && binding.slot == target.slot)
            continue;
        const BindingRelation::Kind kind = BindingRelation::classify(target, binding);
        if (kind == BindingRelation::Kind::HardConflict) {
            change.conflicts.append(binding);
            continue;
        }
        if (kind != BindingRelation::Kind::ConversionRequired)
            continue;
        BindingResolver::Binding converted;
        if (!change.hasConversion
            && conversionCanApply(target, binding, effective, &converted)) {
            change.hasConversion = true;
            change.conversionSource = binding;
            change.conversionTarget = converted;
        } else {
            // A second candidate or a conversion that would create another
            // conflict remains destructive; never guess which Press to alter.
            change.conflicts.append(binding);
        }
    }
    if (change.hasConversion && !change.conflicts.isEmpty()) {
        change.conflicts.append(change.conversionSource);
        change.hasConversion = false;
        change.conversionSource = {};
        change.conversionTarget = {};
    }
    return change;
}

bool BindingEditorModel::pendingContextMatches(const PendingChange& change) const
{
    if (m_deviceGroup != change.target.deviceGroup)
        return false;
    if (selectedProfile() != change.target.deviceProfile)
        return false;
    const EditSource source = editSource(change.target.deviceGroup, change.target.deviceProfile);
    if (source.presetId != change.presetId)
        return false;
    return (source.presetId.isEmpty() || source.live) == change.live;
}

QString BindingEditorModel::conflictMessageFor(
    const BindingResolver::Binding& target,
    const BindingResolver::Binding& partner,
    const QString& displayLabel) const
{
    const auto* other = ActionCatalog::find(partner.actionId);
    const QString otherLabel = other ? other->label : partner.actionId;
    const GestureSpec targetGesture = target.gesture();
    const GestureSpec partnerGesture = partner.gesture();
    if (targetGesture.kind == GestureSpec::Kind::Press
        || partnerGesture.kind == GestureSpec::Kind::Press) {
        const QString timed = targetGesture.kind == GestureSpec::Kind::Press
            ? partnerGesture.label() : targetGesture.label();
        return NativeText::get(
            //: Binding conflict; %1 is the control, %2 the existing action, and %3 the requested gesture.
            //% "%1 uses Press for %2. It cannot be distinguished from %3 in this context without changing its button-down behavior."
            QT_TRID_NOOP("gamehq.input.conflict.press_timed"),
            "%1 uses Press for %2. It cannot be distinguished from %3 in this context without changing its button-down behavior.")
            .arg(displayLabel, otherLabel, timed);
    }
    return NativeText::get(
        //: Binding conflict; %1 is the control, %2 the gesture, and %3 the existing action.
        //% "%1 · %2 is already assigned to %3 in this context."
        QT_TRID_NOOP("gamehq.input.conflict.already_assigned"),
        "%1 · %2 is already assigned to %3 in this context.")
        .arg(displayLabel, targetGesture.label(), otherLabel);
}

QString BindingEditorModel::compatibilityMessageFor(
    const PendingChange& change, const QString& displayLabel) const
{
    const auto* existingAction = ActionCatalog::find(change.conversionSource.actionId);
    const QString existingLabel = existingAction ? existingAction->label
                                                  : change.conversionSource.actionId;
    const GestureSpec requested = change.target.gesture();
    if (requested.kind == GestureSpec::Kind::Tap && requested.tapCount >= 2) {
        return NativeText::get(
            //: Full binding-compatibility explanation; %1 control, %2 existing action, %3 gesture, %4 locale-formatted milliseconds.
            //% "%1 currently activates %2 immediately when the button is pressed.\n\nTo also use %1 for %3, GameHQ must change %2 from Press to Single tap.\n\n%2 will then activate after the button is released and may wait up to %4 ms to rule out the %3 action."
            QT_TRID_NOOP("gamehq.input.compatibility.convert_press_with_wait"),
            "%1 currently activates %2 immediately when the button is pressed.\n\nTo also use %1 for %3, GameHQ must change %2 from Press to Single tap.\n\n%2 will then activate after the button is released and may wait up to %4 ms to rule out the %3 action.")
            .arg(displayLabel, existingLabel, requested.label(),
                 QLocale().toString(m_runtime->timing().multiTapIntervalMs));
    }
    return NativeText::get(
        //: Full binding-compatibility explanation; %1 control, %2 existing action, %3 gesture.
        //% "%1 currently activates %2 immediately when the button is pressed.\n\nTo also use %1 for %3, GameHQ must change %2 from Press to Single tap.\n\n%2 will then activate after the button is released."
        QT_TRID_NOOP("gamehq.input.compatibility.convert_press"),
        "%1 currently activates %2 immediately when the button is pressed.\n\nTo also use %1 for %3, GameHQ must change %2 from Press to Single tap.\n\n%2 will then activate after the button is released.")
        .arg(displayLabel, existingLabel, requested.label());
}

bool BindingEditorModel::captureInput(const QString& deviceGroup, const QString& triggerCode,
                                      const QString& displayLabel)
{
    if (!m_captureActive || deviceGroup != m_deviceGroup || triggerCode.isEmpty())
        return false;
    // The dialog records into its draft rather than saving on the spot: a
    // combination needs two buttons and a gesture needs choosing.
    if (m_editorOpen)
        return editorCaptureInput(deviceGroup, triggerCode);

    const QString profile = selectedProfile();
    const auto effective = editedBindings(deviceGroup, profile);
    // The gesture belongs to the slot, not to the trigger being captured: an
    // empty secondary Screenshot is still a tap, a cleared Save Replay is
    // still a hold. Inheriting it here keeps the relation classification below
    // honest — a guessed "press" manufactured HardConflicts on any trigger
    // that already carried a timed gesture.
    const BindingResolver::Gesture gesture =
        editedGesture(deviceGroup, profile, m_captureActionId, m_captureSlot);
    BindingResolver::Binding target{deviceGroup, profile, m_captureActionId, m_captureSlot,
                                    triggerCode, gesture.activation, gesture.holdMs, false,
                                    gesture.tapCount};
    if (deviceGroup != QLatin1String("controller")) {
        target.activation = QStringLiteral("press");
        target.holdMs = 0;
        target.tapCount = 1;
    }

    // One shared policy decides what the new binding means next to every
    // existing one. Only HardConflict blocks; the softer tiers are recorded so
    // the editor can explain the result without refusing a valid assignment.
    PendingChange change = pendingChangeFor(target);
    BindingRelation::Kind notice = BindingRelation::Kind::None;
    BindingResolver::Binding noticePartner;
    for (const auto& binding : effective) {
        if (binding.actionId == target.actionId && binding.slot == target.slot)
            continue;
        const BindingRelation::Kind kind = BindingRelation::classify(target, binding);
        if (noticeSeverity(kind) > noticeSeverity(notice)) {
            notice = kind;
            noticePartner = binding;
        }
    }

    m_captureActive = false;
    m_capturePrompt.clear();
    emit captureChanged();
    if (!change.conflicts.isEmpty()) {
        m_pending = change;
        m_conflictPending = true;
        m_conflictMessage = conflictMessageFor(target, change.conflicts.first(), displayLabel);
        setRelationNotice(BindingRelation::kindId(BindingRelation::Kind::HardConflict),
                          m_conflictMessage);
        emit conflictChanged();
        return true;
    }
    if (change.hasConversion) {
        m_pending = change;
        m_compatibilityPending = true;
        m_compatibilityMessage = compatibilityMessageFor(change, displayLabel);
        setRelationNotice(BindingRelation::kindId(BindingRelation::Kind::ConversionRequired),
                          m_compatibilityMessage);
        emit compatibilityChanged();
        return true;
    }

    // A rejected chord or a failed write leaves its own explanation in place;
    // do not overwrite it with a success notice.
    if (!applyChange(change))
        return true;
    setRelationNotice(BindingRelation::kindId(notice),
                      noticeTextFor(notice, target, noticePartner, displayLabel));
    return true;
}

QString BindingEditorModel::noticeTextFor(BindingRelation::Kind kind,
                                          const BindingResolver::Binding& target,
                                          const BindingResolver::Binding& partner,
                                          const QString& displayLabel) const
{
    if (kind == BindingRelation::Kind::None)
        return {};
    const auto* targetAction = ActionCatalog::find(target.actionId);
    const auto* partnerAction = ActionCatalog::find(partner.actionId);
    if (!targetAction || !partnerAction)
        return {};

    switch (kind) {
    case BindingRelation::Kind::ContextOverride:
        // Saved, but the user should know one of the two only runs in context.
        return NativeText::get(
            //: Non-blocking binding notice; %1 and %2 are actions and %3 is the active scope.
            //% "%1 replaces %2 while %3 is active. Both are saved."
            QT_TRID_NOOP("gamehq.input.relation.context_override"),
            "%1 replaces %2 while %3 is active. Both are saved.")
            .arg(targetAction->label, partnerAction->label,
                 scopeLabel(targetAction->scope == ActionCatalog::Scope::Global
                                ? partnerAction->scope : targetAction->scope));
    case BindingRelation::Kind::Redundant:
        return NativeText::get(
            //: Non-blocking binding notice; %1 is the existing action.
            //% "%1 already does the same thing here. The duplicate has no effect."
            QT_TRID_NOOP("gamehq.input.relation.redundant"),
            "%1 already does the same thing here. The duplicate has no effect.")
            .arg(partnerAction->label);
    case BindingRelation::Kind::SharedGesture:
        return NativeText::get(
            //: Non-blocking binding notice; %1 control, %2/%4 gestures, %3/%5 actions.
            //% "%1 is shared: %2 = %3, %4 = %5."
            QT_TRID_NOOP("gamehq.input.relation.shared_gesture"),
            "%1 is shared: %2 = %3, %4 = %5.")
            .arg(displayLabel,
                 gestureLabel(target), targetAction->label,
                 gestureLabel(partner), partnerAction->label);
    case BindingRelation::Kind::ConversionRequired:
    case BindingRelation::Kind::HardConflict:
    case BindingRelation::Kind::None:
        break;
    }
    return {};
}

QString BindingEditorModel::gestureLabel(const BindingResolver::Binding& binding)
{
    return binding.gesture().label();
}

bool BindingEditorModel::legacyCopyAvailable() const
{
    if (m_deviceGroup != QLatin1String("controller") || !m_controllerSpecific)
        return false;
    const QString profile = selectedProfile();
    if (profile.isEmpty() || ControllerIdentity::isLegacySlotFingerprint(profile))
        return false;
    for (const BindingOverrideRow& row : m_database->listBindingOverrides()) {
        if (row.deviceGroup == QLatin1String("controller")
            && ControllerIdentity::isLegacySlotFingerprint(row.deviceProfile))
            return true;
    }
    return false;
}

void BindingEditorModel::copyLegacyOverridesToController()
{
    if (!legacyCopyAvailable())
        return;
    const QString profile = selectedProfile();
    const auto rows = m_database->listBindingOverrides();
    QSet<QString> owned;   // keys this controller already has its own row for
    for (const BindingOverrideRow& row : rows) {
        if (row.deviceGroup == QLatin1String("controller") && row.deviceProfile == profile)
            owned.insert(row.actionId + QLatin1Char('#') + QString::number(row.slot));
    }
    for (BindingOverrideRow row : rows) {
        if (row.deviceGroup != QLatin1String("controller")
            || !ControllerIdentity::isLegacySlotFingerprint(row.deviceProfile))
            continue;
        // Copy, never move — the slot rows keep covering pads that cannot be
        // identified — and never clobber a row already saved for this pad.
        if (owned.contains(row.actionId + QLatin1Char('#') + QString::number(row.slot)))
            continue;
        row.deviceProfile = profile;
        m_database->upsertBindingOverride(row);
    }
    // Genuine legacy-row operation (it writes binding_overrides), so it keeps
    // the broad reload rather than the preset-era refreshAfterWrite().
    reloadAndRefresh();
}

void BindingEditorModel::retryConflictCapture()
{
    if (!m_conflictPending)
        return;
    if (!pendingContextMatches(m_pending)) {
        // The draft belongs to a context that is no longer current: cancelling
        // it beats re-arming capture for another group's or preset's table.
        dismissConflict();
        if (m_editorOpen)
            closeAssignmentEditor();
        return;
    }
    const QString actionId = m_pending.target.actionId;
    const int slot = m_pending.target.slot;
    const bool dialogDraft = m_editorOpen && m_editorActionId == actionId && m_editorSlot == slot;
    dismissConflict();
    if (dialogDraft)
        beginTriggerCapture(1);
    else
        beginCapture(actionId, slot);
}

void BindingEditorModel::confirmCompatibility()
{
    if (!m_compatibilityPending)
        return;
    const PendingChange change = m_pending;
    if (!pendingContextMatches(change)) {
        // Device group, profile or open preset moved after the prompt opened.
        // Writing this draft now would change another preset's table, so the
        // stale draft is cancelled instead.
        dismissCompatibility();
        if (m_editorOpen)
            closeAssignmentEditor();
        return;
    }
    const QString triggerLabel = formatTrigger(change.conversionSource);
    const auto* convertedAction = ActionCatalog::find(change.conversionSource.actionId);
    const auto* targetAction = ActionCatalog::find(change.target.actionId);
    dismissCompatibility();
    if (!applyChange(change))
        return;
    setRelationNotice(
        QStringLiteral("shared_gesture"),
        QStringLiteral("%1 now uses Single tap for %2 and %3 for %4.")
            .arg(triggerLabel,
                 convertedAction ? convertedAction->label : change.conversionSource.actionId,
                 change.target.gesture().label(),
                 targetAction ? targetAction->label : change.target.actionId));
    closeAssignmentEditor();
}

void BindingEditorModel::dismissCompatibility()
{
    if (!m_compatibilityPending)
        return;
    m_compatibilityPending = false;
    m_compatibilityMessage.clear();
    m_pending = {};
    emit compatibilityChanged();
}

void BindingEditorModel::retryCompatibilityCapture()
{
    if (!m_compatibilityPending)
        return;
    if (!pendingContextMatches(m_pending)) {
        dismissCompatibility();
        if (m_editorOpen)
            closeAssignmentEditor();
        return;
    }
    const QString actionId = m_pending.target.actionId;
    const int slot = m_pending.target.slot;
    const bool dialogDraft = m_editorOpen && m_editorActionId == actionId && m_editorSlot == slot;
    dismissCompatibility();
    if (dialogDraft)
        beginTriggerCapture(1);
    else
        beginCapture(actionId, slot);
}

void BindingEditorModel::setControllerProfile(const ControlId::DeviceProfile& profile)
{
    // While controller-specific editing is on, the edited controller is pinned
    // (cpo-c05): the user selected this pad, so another provider speaking, a
    // backend takeover or a disconnect is diagnostics — never identity. Without
    // this, the next provider event silently retargets the editor (or clears
    // the selection), and the following write lands on a controller the user
    // never chose. The selection changes only through the explicit
    // controller-specific toggle.
    if (m_controllerSpecific && !m_controller.fingerprint.isEmpty()
        && profile.fingerprint != m_controller.fingerprint)
        return;
    // Every press reports its controller; only a different one changes the page.
    if (profile == m_controller)
        return;

    const bool availabilityChanged = m_controller.fingerprint.isEmpty() != profile.fingerprint.isEmpty();
    m_controller = profile;
    if (m_controllerSpecific && m_controller.fingerprint.isEmpty()) {
        m_controllerSpecific = false;
        emit controllerSpecificChanged();
    }
    emit controllerProfileChanged();
    if (m_deviceGroup == QLatin1String("controller") || availabilityChanged)
        invalidateRows();
}

void BindingEditorModel::rekeyController(const QString& previousFingerprint,
                                         const QString& fingerprint)
{
    // The pin (cpo-c05) is the pad the user chose, not the id string it had:
    // without this the pin kept the dead id and setControllerProfile refused
    // the new one, so edits landed on a controller that no longer exists.
    if (previousFingerprint.isEmpty() || fingerprint.isEmpty()
        || previousFingerprint == fingerprint || m_controller.fingerprint != previousFingerprint)
        return;
    m_controller.fingerprint = fingerprint;
    emit controllerProfileChanged();
    if (m_deviceGroup == QLatin1String("controller"))
        invalidateRows();
}

void BindingEditorModel::setLastFiredAction(const QString& actionId)
{
    m_lastFiredActionId = actionId;
    refreshLastFiredAction();
}

void BindingEditorModel::refreshLastFiredAction()
{
    const auto* action = ActionCatalog::find(m_lastFiredActionId);
    const QString text = m_lastFiredActionId.isEmpty()
        ? NativeText::get(
              //: Binding-editor status shown before any shortcut has fired.
              //% "No action fired yet"
              QT_TRID_NOOP("gamehq.input.model.no_action_fired"),
                          "No action fired yet")
        : action ? action->label : m_lastFiredActionId;
    if (m_lastFiredAction == text)
        return;
    m_lastFiredAction = text;
    emit lastFiredActionChanged();
}
