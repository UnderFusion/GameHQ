// InputEngine: the constructor's signal wiring - binding editor and preset
// model seams, config reactions, keyboard/mouse delivery, the legacy backends,
// the GameInput router and the Sony Raw Input side channels. Split out of
// InputEngine.cpp (aud3-s3); the class itself is declared in InputEngine.h.
// Each function runs once, from the constructor, in the constructor's order.
#include "input/InputEngine.h"
#include "input/InputEngine_Internal.h"

#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"
#include "input/GameInputRouter.h"
#include "gameinput/ProductionGameInputApi.h"
#include "input/BindingEditorModel.h"
#include "input/BindingRuntime.h"
#include "input/ControlId.h"
#include "input/DualSenseDevice.h"
#include "input/Gamepad.h"
#include "input/HotkeyManager.h"
#include "input/InputDiagnostics.h"
#include "input/MappingPresetModel.h"
#include "input/MouseHookDevice.h"
#include "input/WinMMDevice.h"
#include "input/XInputDevice.h"
#include "localization/NativeText.h"
#include "storage/CaptureDatabase.h"

#include <QDebug>

#include <windows.h>

using InputEngineInternal::gameInputDeviceKey;
using InputEngineInternal::keyboardTrigger;

// cpo-p06: the preset library/assignment facade's providers and the binding
// editor's write, validation and hotkey seams.
void InputEngine::wireBindingEditor()
{
    connect(m_bindingEditor.get(), &BindingEditorModel::deviceGroupChanged, this, [this] {
        m_mappingPresets->setDeviceGroup(m_bindingEditor->deviceGroup());
    });
    m_mappingPresets->setRuntimeRefresh([this] { refreshResolvedPreset(); });
    m_mappingPresets->setEffectiveTableProvider(
        [this](const QString& group, const QString& profile) {
            return m_runtime->effectiveBindings(group, profile);
        });
    m_mappingPresets->setPinnedProfileProvider(
        [this] { return m_bindingEditor->pinnedProfile(); });
    m_mappingPresets->setPendingEditProvider([this] { return m_bindingEditor->pendingEdit(); });
    for (auto signal : {&BindingEditorModel::editorChanged, &BindingEditorModel::captureChanged,
                        &BindingEditorModel::conflictChanged, &BindingEditorModel::compatibilityChanged})
        connect(m_bindingEditor.get(), signal, m_mappingPresets.get(),
                &MappingPresetModel::refreshPendingEdit);
    m_mappingPresets->setTargetProvider([this](const QString& group, const QString& pinned) {
        // Provenance, never key syntax (cpo-p04/p05 reused): durable identity ->
        // `controller`; a weak one may only persist through a real slot alias.
        MappingPresetModel::Provenance provenance;
        const auto* logical =
            pinned.isEmpty() ? nullptr : m_providers.registry().controller(pinned);
        provenance.known = logical != nullptr;
        if (logical) {
            provenance.durable = logical->confidence == ModernInput::IdentityConfidence::Strong;
            provenance.displayName = logical->displayName;
            for (const auto& attachment : logical->providers) {
                if (!attachment.providerDeviceId.isEmpty())
                    provenance.slotAliases.append(attachment.providerDeviceId);
            }
            provenance.slotAliases.append(m_runtime->resolver().aliasesFor(pinned));
        }
        return MappingPresetModel::targetFromProvenance(group, pinned, provenance);
    });
    // cpo-p06 phase C: the editor's write path lands in a named preset from
    // here on. The editor keeps its draft/conflict/hotkey logic; the model owns
    // which preset a target edit belongs to (adopt-and-mask included).
    m_bindingEditor->setPresetSink(
        [this](const QVector<BindingEditorModel::PresetEdit>& edits) {
            QVector<MappingPresetModel::ContentEdit> batch;
            batch.reserve(edits.size());
            for (const BindingEditorModel::PresetEdit& edit : edits) {
                MappingPresetModel::ContentEdit out;
                out.actionId = edit.actionId;
                out.slot = edit.slot;
                out.remove = edit.remove;
                out.row.actionId = edit.actionId;
                out.row.slot = edit.slot;
                out.row.triggerCode = edit.triggerCode;
                out.row.activation = edit.activation;
                out.row.holdMs = edit.holdMs;
                out.row.unbound = edit.unbound;
                out.row.tapCount = edit.tapCount;
                batch.append(out);
            }
            return m_mappingPresets->applyContentEdits(batch);
        });
    // The editor shows and checks the preset open in "Editing preset" - the one
    // its writes land in (editingPresetId() is the shared rule) - and follows
    // that selection as it changes.
    m_bindingEditor->setEditSourceProvider(
        [this](const QString& group, const QString& profile) {
            BindingEditorModel::EditSource source;
            if (group != m_mappingPresets->deviceGroup())
                return source;
            source.presetId = m_mappingPresets->editingPresetId();
            if (source.presetId.isEmpty())
                return source;
            source.rows = m_db->mappingPresetRows(source.presetId);
            source.live = m_runtime->resolver().presetTableId(group, profile) == source.presetId;
            return source;
        });
    connect(m_mappingPresets.get(), &MappingPresetModel::selectionChanged, this,
            [this] { m_bindingEditor->refreshRows(); });
    // OS half of the binding transaction. The editor calls this *before* it
    // writes anything, so a chord Windows refuses can never be persisted and
    // shown as a working shortcut.
    m_bindingEditor->setGlobalChordValidator([](const QString& chord) {
        return HotkeyManager::parseChord(chord).rejectionReason;
    });
    m_bindingEditor->setHotkeyApply(
        [this](const QString& actionId, int slot, const QString& chord, QString* reason) {
            if (!m_hotkeys)
                return true;
            if (chord.isEmpty()) {
                // Empty chord means "release the slot" — used by the rollback
                // path when the action had no previous keyboard binding.
                m_hotkeys->clearBindingSlot(actionId, slot);
                return true;
            }
            const auto parsed = HotkeyManager::parseChord(chord);
            if (!parsed.valid) {
                if (reason)
                    *reason = parsed.rejectionReason;
                return false;
            }
            if (m_hotkeys->applyBindingSlot(actionId, slot, parsed.modifiers, parsed.vk))
                return true;
            if (reason) {
                *reason = QStringLiteral("This shortcut is already used by Windows or "
                                         "another application.");
            }
            return false;
        });
}

void InputEngine::wireConfig()
{
    connect(m_config, &ConfigManager::valueChanged, this,
            [this](const QString& key, const QVariant&) {
                if (key == ConfigKeys::InputViewBackCaptureFallback) {
                    applyViewBackFallbackPolicies();
                    return;
                }
                if (key == ConfigKeys::InputModernControllerSupport) {
                    const bool off = m_config->value(key).toString() == QLatin1String("off");
                    m_gameInput->setMode(off
                        ? ModernInput::GameInputRouter::SupportMode::Off
                        : ModernInput::GameInputRouter::SupportMode::Auto);
                    return;
                }
                if (key != ConfigKeys::InputDefaultHoldMs
                    && key != ConfigKeys::InputMultiTapIntervalMs
                    && key != ConfigKeys::InputChordWindowMs)
                    return;
                applyGestureTiming();
                reloadBindings();
            });
    // A group or all reset drops the overrides without naming a key.
    connect(m_config, &ConfigManager::groupReset, this, [this](const QString& prefix) {
        if (!prefix.isEmpty() && !QLatin1String("input.").startsWith(prefix)
            && !prefix.startsWith(QLatin1String("input")))
            return;
        applyViewBackFallbackPolicies();
        applyGestureTiming();
        reloadBindings();
    });
}

void InputEngine::wireKeyboardMouse()
{
    connect(m_runtime.get(), &BindingRuntime::actionTriggered,
            this, &InputEngine::dispatchAction);
    if (m_hotkeys) {
        connect(m_hotkeys, &HotkeyManager::hotkeyTriggered, this,
                [this](const QString& actionId, int, quint32 vk, quint32 modifiers) {
                    if (m_bindingEditor->captureActive()
                        && m_bindingEditor->deviceGroup() == QLatin1String("keyboard")) {
                        // The live Windows registration may be the retained
                        // shortcut when the selected preset's chord was busy.
                        Qt::KeyboardModifiers keys;
                        if (modifiers & MOD_CONTROL) keys |= Qt::ControlModifier;
                        if (modifiers & MOD_ALT) keys |= Qt::AltModifier;
                        if (modifiers & MOD_SHIFT) keys |= Qt::ShiftModifier;
                        const int key = vk >= VK_F1 && vk <= VK_F24
                            ? int(Qt::Key_F1) + int(vk - VK_F1) : int(vk);
                        const auto chord = keyboardTrigger(key, keys.toInt());
                        m_bindingEditor->captureInput(QStringLiteral("keyboard"), chord, chord);
                        return;
                    }
                    dispatchAction(actionId, {}, QStringLiteral("keyboard"), {});
                });
    }
    connect(m_mouse.get(), &MouseHookDevice::buttonPressed, this,
            [this](const QString& code, int generation) {
                // A press queued from the hook thread can arrive after the
                // hook was stopped — or stopped AND restarted, which an
                // isRunning() check would wrongly accept. Anything from a
                // previous hook lifetime is dropped: its release was never
                // captured, so acting on it would arm a gesture no release
                // will ever end.
                if (m_shuttingDown || generation != m_mouse->generation())
                    return;
                QString label = code;
                if (code == MouseHookDevice::ButtonBack) label = QStringLiteral("Mouse Back");
                else if (code == MouseHookDevice::ButtonForward) label = QStringLiteral("Mouse Forward");
                else if (code == MouseHookDevice::ButtonMiddle) label = QStringLiteral("Middle Mouse");
                beginInput(label);
                if (m_bindingEditor->captureInput(QStringLiteral("mouse"), code, label))
                    return;
                m_runtime->press(QStringLiteral("mouse"), {}, code,
                                 primaryScope(), fallbackScope());
            });
    connect(m_mouse.get(), &MouseHookDevice::buttonReleased, this,
            [this](const QString& code, int) {
                if (m_shuttingDown)
                    return;
                // Releases process regardless of generation: releasing an
                // unpressed control is a safe no-op, dropping a real one
                // risks a stuck control.
                m_runtime->release(QStringLiteral("mouse"), {}, code);
                stopNavRepeatOnRelease(code);
            });
    // Capturing a first mouse binding must see the buttons before any mouse
    // binding exists, so the hook follows the editor's capture state too.
    connect(m_bindingEditor.get(), &BindingEditorModel::captureChanged,
            this, &InputEngine::syncMouseMonitoring);
    connect(m_bindingEditor.get(), &BindingEditorModel::editorChanged,
            this, &InputEngine::syncMouseMonitoring);
    connect(m_bindingEditor.get(), &BindingEditorModel::deviceGroupChanged,
            this, &InputEngine::syncMouseMonitoring);
}

void InputEngine::createLegacyBackends()
{
    auto sonyPad = std::make_unique<DualSenseDevice>();
    m_sonyPad = sonyPad.get();
    attachGamepad(std::move(sonyPad), QStringLiteral("Sony controller"));

    auto xinputPad = std::make_unique<XInputDevice>();
    m_xinputPad = xinputPad.get();
    attachGamepad(std::move(xinputPad), QStringLiteral("XInput controller"));
    connect(m_xinputPad, &XInputDevice::slotConnectionChanged, this,
            [this](int slot, bool connected) {
                const auto profile = m_xinputPad->profileForSlot(slot);
                if (connected)
                    observeLegacyBackend(m_xinputPad, profile);
                else
                    removeLegacyBackend(m_xinputPad, profile.fingerprint);
            });

    auto winmmPad = std::make_unique<WinMMDevice>();
    m_winmmPad = winmmPad.get();
    attachGamepad(std::move(winmmPad), QStringLiteral("WinMM joystick"));
}

void InputEngine::createGameInput()
{
    const bool modernOff = m_config->value(ConfigKeys::InputModernControllerSupport).toString()
        == QLatin1String("off");
    m_gameInput = std::make_unique<ModernInput::GameInputRouter>(
        std::make_unique<ModernInput::ProductionGameInputApi>(),
        modernOff ? ModernInput::GameInputRouter::SupportMode::Off
                  : ModernInput::GameInputRouter::SupportMode::Auto,
        m_db);
    // One registry + one capability router across GameInput AND the legacy
    // backends: the physical Share/Guide dedup (t25) lives in m_providers.
    m_gameInput->setProviderIntegration(&m_providers);
    // Every provider executes under the canonical logical-controller profile.
    // Legacy fingerprints and slot names are compatibility aliases only.
    const auto gameInputProfile = [this](const QString& logicalId) {
        configureLogicalProfile(logicalId);
        return logicalId;
    };
    connect(m_gameInput.get(), &ModernInput::GameInputRouter::systemControlPressed,
            this, [this, gameInputProfile](const QString& control, const QString& logicalId,
                         const QString& displayName) {
                // cpo-o06e: the raw edge, before any capture or routing — what is
                // held right now is what the release handoff waits for.
                m_held.notePressed(gameInputDeviceKey(logicalId), control);
                if (m_overlayReleaseActive)
                    return;   // a close is waiting for neutral: no actions fire
                if (control == ControlId::Capture || control == ControlId::Guide)
                    m_systemControlOrigins.insert(logicalId + QChar(0x1f) + control,
                        {ModernInput::ControllerProvider::GameInput,
                         {ModernInput::ControllerProvider::GameInput}});
                InputDiagnostics::instance().noteControl(control, QStringLiteral("GameInput"));
                m_bindingEditor->noteObservedControl(control);
                const auto family = ControlId::ControllerFamily::Generic;
                const auto* logical = m_providers.registry().controller(logicalId);
                m_bindingEditor->setControllerProfile({
                    QStringLiteral("GameInput"), logicalId, family,
                    displayName, logical ? logical->modelFingerprint : QString()});
                beginInput((displayName.isEmpty() ? QStringLiteral("Controller") : displayName)
                           + QStringLiteral(": ") + ControlId::label(control, family));
                if (m_bindingEditor->captureInput(QStringLiteral("controller"), control,
                                                  ControlId::label(control, family)))
                    return;
                // cpo-p05: the same shared route seam the legacy path uses - an
                // assigned winner is planned and published before this first
                // press can act under an inherited table.
                const QString logicalProfile = gameInputProfile(logicalId);
                ensureMappingRoute(logicalProfile);
                m_runtime->press(QStringLiteral("controller"), logicalProfile,
                                 control, primaryScope(), fallbackScope(),
                                 control == ControlId::Capture || control == ControlId::Guide);
            });
    connect(m_gameInput.get(), &ModernInput::GameInputRouter::inputInterrupted,
            this, &InputEngine::cancelLostController);
    connect(m_gameInput.get(), &ModernInput::GameInputRouter::systemControlReleased,
            this, [this, gameInputProfile](const QString& control, const QString& logicalId,
                         const QString&) {
                // cpo-o06e: the release is tracked even while a close waits, so
                // the handoff can see the pad become neutral. Releases never fire
                // actions that a suppression would have to swallow.
                m_held.noteReleased(gameInputDeviceKey(logicalId), control);
                noteSystemControlReleased(logicalId, control,
                                          ModernInput::ControllerProvider::GameInput);
                m_runtime->release(QStringLiteral("controller"), gameInputProfile(logicalId),
                                   control);
                stopNavRepeatOnRelease(control);
                restampSystemControlRelease(logicalId, control);
            });
    connect(m_gameInput.get(), &ModernInput::GameInputRouter::sessionFallback,
            this, [this](const QString& reason) {
                traceProviderLifecycle(QStringLiteral("fallback: ") + reason);
                stopNavRepeat();
                m_runtime->cancelAll();
                m_legacyViewFallbackHeld.clear();
            });
    connect(m_gameInput.get(), &ModernInput::GameInputRouter::lifecycleReset,
            this, [this](const QString& logicalId, const QString& reason) {
                traceProviderLifecycle(QStringLiteral("reset-before: ") + reason);
                // cpo-o06e: the device is gone, so whatever it was holding went
                // with it — a handoff must not wait for a controller that cannot
                // deliver the release.
                m_held.noteDeviceGone(gameInputDeviceKey(logicalId));
                for (const QString& control : {ControlId::Capture, ControlId::Guide}) {
                    const QString key = logicalId + QChar(0x1f) + control;
                    m_systemControlOrigins.remove(key);
                    m_systemControlReleases.remove(key);
                }
                traceProviderLifecycle(QStringLiteral("reset-after: ") + reason);
                cancelLostController(logicalId);
            });
    connect(m_gameInput.get(), &ModernInput::GameInputRouter::logicalControllerRekeyed,
            this, [this](const QString& previous, const QString& logicalId) {
                m_held.noteDeviceGone(gameInputDeviceKey(previous));
                m_held.noteDevicePresent(gameInputDeviceKey(logicalId));
                configureLogicalProfile(logicalId, {previous});
                m_bindingEditor->rekeyController(previous, logicalId);
                traceProviderLifecycle(QStringLiteral("rekey"));
            });
    connect(m_gameInput.get(), &ModernInput::GameInputRouter::statusChanged,
            this, &InputEngine::modernControllerChanged);
    connect(m_gameInput.get(), &ModernInput::GameInputRouter::statusChanged,
            this, [this] { traceProviderLifecycle(QStringLiteral("runtime-status")); });
    connect(m_gameInput.get(), &ModernInput::GameInputRouter::deviceConnected,
            this, [this](const QString& logicalId, bool) {
                m_held.noteDevicePresent(gameInputDeviceKey(logicalId));
                traceProviderLifecycle(QStringLiteral("GameInput-attached"));
                emit modernControllerChanged();
            });
    connect(m_gameInput.get(), &ModernInput::GameInputRouter::deviceDisconnected,
            this, [this](const QString& logicalId) {
                m_held.noteDeviceGone(gameInputDeviceKey(logicalId));
                traceProviderLifecycle(QStringLiteral("GameInput-detached"));
                emit modernControllerChanged();
            });
}

void InputEngine::wireSonyBackend()
{
    // The Raw Input backend sees every HID arrival/removal (debounced),
    // including XInput and DirectInput devices. Use it as the hot-plug
    // trigger for the polling backends so they detect new pads immediately
    // without continuously probing empty slots.
    connect(m_sonyPad, &DualSenseDevice::deviceTopologyChanged, this, [this] {
        qInfo() << "Input: device topology changed — rescanning fallback backends";
        m_xinputPad->rescan();
        m_winmmPad->rescanAfterTopologyChange();
        updateXInputIdentity();
        updateWinMMStandby();
    });

    // Production selective Raw HID path (t26): a bound button usage on a
    // gamepad-class HID device no backend drives (WM_INPUT → usage transition
    // → canonical raw control) routes through the shared capability router
    // and then into the binding runtime like any other control.
    connect(m_sonyPad, &DualSenseDevice::rawHidControl, this,
            [this](const QString& identity, const QString& control, bool pressed) {
                const auto result = m_providers.routeRawHidEdge(
                    identity, control, pressed, quint64(m_controllerClock.elapsed()));
                const QString logicalId = m_providers.registry().logicalIdFor(
                    ModernInput::ControllerProvider::RawHid, identity);
                configureLogicalProfile(logicalId);
                // cpo-p05: selective Raw-HID is a mapping route like any other;
                // the same shared seam plans its winner before the first press.
                if (!logicalId.isEmpty())
                    ensureMappingRoute(logicalId);
                for (const QString& release : result.safeReleases)
                    m_runtime->release(QStringLiteral("controller"), logicalId, release);
                if (!result.accepted)
                    return;
                const auto family = ControlId::ControllerFamily::Generic;
                if (pressed) {
                    InputDiagnostics::instance().noteControl(
                        control, QStringLiteral("Raw HID"));
                    m_bindingEditor->noteObservedControl(control);
                    m_bindingEditor->setControllerProfile({
                        QStringLiteral("Raw HID"), logicalId, family,
                        QStringLiteral("Raw HID controller")});
                    beginInput(ControlId::label(control, family));
                    if (m_bindingEditor->captureInput(QStringLiteral("controller"),
                                                      control,
                                                      ControlId::label(control, family)))
                        return;
                    m_runtime->press(QStringLiteral("controller"), logicalId, control,
                                     primaryScope(), fallbackScope());
                } else {
                    m_runtime->release(QStringLiteral("controller"), logicalId, control);
                    stopNavRepeatOnRelease(control);
                }
            });
    connect(m_sonyPad, &DualSenseDevice::rawHidInterrupted, this,
            [this](const QString& identity) {
                cancelLostController(m_providers.registry().logicalIdFor(
                    ModernInput::ControllerProvider::RawHid, identity));
            });
    connect(m_sonyPad, &DualSenseDevice::rawHidDeviceRemoved, this,
            [this](const QString& identity) {
                cancelLostController(m_providers.registry().logicalIdFor(
                    ModernInput::ControllerProvider::RawHid, identity));
                m_providers.removeRawHid(identity);
            });

    // Surface cloaked pads (present in Windows, hidden from apps by a HID
    // filter driver) in Settings instead of silently detecting nothing.
    connect(m_sonyPad, &DualSenseDevice::hiddenPadsChanged, this,
            [this](const QStringList& pads, bool hidHidePresent) {
                if (pads.isEmpty()) {
                    setControllerWarning({}, false);
                    return;
                }
                const QString names = pads.join(QStringLiteral(", "));
                if (hidHidePresent) {
                    setControllerWarning(
                        //: Hidden-controller warning; %1 lists the hidden controllers.
                        //% "%1 is connected but hidden from applications by the HidHide driver (installed with DSX, DS4Windows, or reWASD)."
                        NativeText::get(QT_TRID_NOOP("gamehq.input.hidden.hidhide"),
                                        "%1 is connected but hidden from applications by the "
                                        "HidHide driver (installed with DSX, DS4Windows, or "
                                        "reWASD).").arg(names),
                        true);
                } else {
                    setControllerWarning(
                        //: Hidden-controller warning; %1 lists the hidden controllers.
                        //% "%1 is connected to Windows but invisible to applications — a HID filter driver is hiding it."
                        NativeText::get(QT_TRID_NOOP("gamehq.input.hidden.filter"),
                                        "%1 is connected to Windows but invisible to "
                                        "applications — a HID filter driver is hiding it.")
                            .arg(names),
                        false);
                }
            });
}
