// InputEngine: keyboard and mouse delivery - the global hotkey sync, the lazy
// mouse hook and the in-app key press/release path. Split out of
// InputEngine.cpp (aud3-s3); the class itself is declared in InputEngine.h.
#include "input/InputEngine.h"
#include "input/InputEngine_Internal.h"

#include "input/ActionCatalog.h"
#include "input/BindingEditorModel.h"
#include "input/BindingRuntime.h"
#include "input/HotkeyManager.h"
#include "input/MouseHookDevice.h"
#include "input/MouseMonitorPolicy.h"
#include "input/SelectiveRawHidFallback.h"

#include <QDebug>

using InputEngineInternal::keyboardTrigger;

void InputEngine::syncKeyboardHotkeys()
{
    if (!m_hotkeys)
        return;

    QList<HotkeyManager::Slot> desiredBindings;
    for (const auto& binding : m_runtime->effectiveBindings(QStringLiteral("keyboard"))) {
        const auto* action = ActionCatalog::find(binding.actionId);
        if (!action || action->scope != ActionCatalog::Scope::Global
            || binding.activation != QLatin1String("press"))
            continue;
        const auto chord = HotkeyManager::parseChord(binding.triggerCode);
        if (!chord.valid) {
            qWarning().noquote() << QStringLiteral("Hotkey: ignored invalid saved binding %1: %2")
                                      .arg(binding.triggerCode, chord.rejectionReason);
            continue;
        }
        desiredBindings.append({binding.actionId, binding.slot, chord});
    }
    m_hotkeys->synchronize(desiredBindings);
}

bool InputEngine::needsMouseMonitoring() const
{
    return MouseMonitorPolicy::needed(
        !m_runtime->effectiveBindings(QStringLiteral("mouse")).isEmpty(),
        m_bindingEditor->deviceGroup(),
        m_bindingEditor->captureActive(),
        m_bindingEditor->editorCaptureStep());
}

void InputEngine::syncMouseMonitoring()
{
    if (!m_started)
        return;
    if (needsMouseMonitoring())
        m_mouse->start();
    else
        m_mouse->stop();   // releases anything still held through buttonReleased
}

bool InputEngine::handleKeyPressed(int key, int modifiers, bool autoRepeat)
{
    // Qt reports a modifier's own key-down before the chord's main key.
    // Keep listening so Ctrl then S produces the same draft as holding Ctrl
    // before pressing Record.
    if (m_bindingEditor->captureActive() && m_bindingEditor->deviceGroup() == QLatin1String("keyboard")
        && (key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt
            || key == Qt::Key_Meta || key == Qt::Key_AltGr || autoRepeat))
        return true;
    const QString trigger = keyboardTrigger(key, modifiers);
    if (trigger.isEmpty())
        return false;
    if (!autoRepeat) {
        beginInput(trigger);
        ModernInput::SelectiveRawHidFallback::instance().observeKeyboard(trigger);
    }
    if (!autoRepeat && m_bindingEditor->captureInput(
            QStringLiteral("keyboard"), trigger, trigger))
        return true;
    if (autoRepeat) {
        // BindingRuntime owns a consistent accelerating repeat curve.
        const auto bindings = m_runtime->effectiveBindings(QStringLiteral("keyboard"));
        for (const auto& binding : bindings) {
            if (binding.triggerCode == trigger)
                return true;
        }
        return false;
    }
    m_heldKeyTriggers.insert(key, { trigger, modifiers });
    return m_runtime->press(QStringLiteral("keyboard"), {}, trigger,
                            primaryScope(), fallbackScope());
}

bool InputEngine::handleKeyReleased(int key, int modifiers)
{
    // Release exactly what this key pressed. Rebuilt from the release-time
    // modifiers, Ctrl let go before the arrow turned "Ctrl+Left" into "Left",
    // which matched nothing: the shortcut stayed held and kept repeating.
    const HeldKeyTrigger held = m_heldKeyTriggers.take(key);
    const QString trigger = held.trigger.isEmpty() ? keyboardTrigger(key, modifiers) : held.trigger;
    bool handled = false;
    if (!trigger.isEmpty()) {
        handled = m_runtime->release(QStringLiteral("keyboard"), {}, trigger);
        stopNavRepeatOnRelease(trigger);
    }
    // A modifier released first ends every shortcut that needed it; the key
    // still down does not start its unmodified binding (it was never pressed).
    int modifier = 0;
    switch (key) {
    case Qt::Key_Control: modifier = Qt::ControlModifier; break;
    case Qt::Key_Shift:   modifier = Qt::ShiftModifier; break;
    case Qt::Key_Alt:     modifier = Qt::AltModifier; break;
    case Qt::Key_Meta:    modifier = Qt::MetaModifier; break;
    default: break;
    }
    if (modifier) {
        for (auto it = m_heldKeyTriggers.begin(); it != m_heldKeyTriggers.end();) {
            if (!(it->modifiers & modifier)) {
                ++it;
                continue;
            }
            handled = m_runtime->release(QStringLiteral("keyboard"), {}, it->trigger) || handled;
            stopNavRepeatOnRelease(it->trigger);
            it = m_heldKeyTriggers.erase(it);
        }
    }
    return handled;
}
