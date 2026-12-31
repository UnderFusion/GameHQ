// InputEngine: construction and teardown, start/reload, the focus-context
// setters (overlay, desktop, playback, release handoff), the View/Back capture
// fallback policy, and status text. The rest of the engine lives in the
// InputEngine_*.cpp units (aud3-s3 split):
//   _Wiring         constructor signal wiring
//   _Providers      legacy backend attachment + press/release delivery
//   _Arbitration    which backend owns the controller role
//   _Actions        scopes, action dispatch table, navigation-repeat seam
//   _KeyboardMouse  hotkeys, mouse hook, in-app key events
//   _Mapping        resolved mapping preset switching (cpo-p05)
//   _Diagnostics    export evidence, button probe, GameInput status
//   _HidHide        hidden-controller fix flow
#include "input/InputEngine.h"

#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"
#include "input/GameInputRouter.h"
#include "input/BindingEditorModel.h"
#include "input/BindingRuntime.h"
#include "input/DualSenseDevice.h"
#include "input/EventLoopStallMonitor.h"
#include "input/Gamepad.h"
#include "input/GestureTiming.h"
#include "input/HotkeyManager.h"
#include "input/InputDiagnostics.h"
#include "input/MappingPresetMaterializer.h"
#include "input/MappingPresetModel.h"
#include "input/MouseHookDevice.h"
#include "storage/CaptureDatabase.h"

#include <QDebug>
#include <QPointer>
#include <QTimer>

#include <windows.h>

InputEngine::InputEngine(ConfigManager* config, CaptureDatabase* db,
                         HotkeyManager* hotkeys, QObject* parent)
    : QObject(parent)
    , m_config(config)
    , m_db(db)
    , m_hotkeys(hotkeys)
    , m_runtime(std::make_unique<BindingRuntime>(db))
    , m_bindingEditor(std::make_unique<BindingEditorModel>(
          db, m_runtime.get(), [this] { reloadBindings(); }))
    , m_mouse(std::make_unique<MouseHookDevice>())
    , m_lastInput(QStringLiteral("Connect a controller and press a button..."))
    , m_controllerStatus(QStringLiteral("No controller detected"))
    , m_navRepeat(this)
{
    m_presetMaterializer = std::make_unique<MappingPresetMaterializer>(db, &m_runtime->resolver());
    // cpo-p05 winner resolution: decision only, driven by the game key and the
    // live controller identity chain. Applying a result is a switch boundary
    // (refreshResolvedPreset), never a per-event decision.
    m_assignmentResolver = std::make_unique<MappingAssignmentResolver>(db);

    // cpo-p06: the preset library/assignment facade QML drives. It writes
    // storage and then asks THIS engine to re-resolve at a safe boundary; it
    // never resolves a winner itself, and library-only operations (create,
    // rename, an unused duplicate) never touch the runtime.
    m_mappingPresets = std::make_unique<MappingPresetModel>(db);
    wireBindingEditor();

    m_controllerClock.start();
    m_viewBackFallbackPolicies = m_config->value(ConfigKeys::InputViewBackCaptureFallback).toMap();
    connect(m_bindingEditor.get(), &BindingEditorModel::controllerProfileChanged,
            this, &InputEngine::viewBackFallbackChanged);
    connect(m_bindingEditor.get(), &BindingEditorModel::controllerSpecificChanged,
            this, &InputEngine::viewBackFallbackChanged);
    // A provider that joins the shown controller can add a real Share button.
    connect(this, &InputEngine::modernControllerChanged,
            this, &InputEngine::viewBackFallbackChanged);
    migrateLegacyHoldSetting();
    applyGestureTiming();
    wireConfig();
    wireKeyboardMouse();
    createLegacyBackends();
    createGameInput();
    wireSonyBackend();
    // The global diagnostic export can outlive this engine and its backends.
    InputDiagnostics::instance().setControllerLayoutReader(
        [pad = QPointer<DualSenseDevice>(m_sonyPad)] {
            return pad ? pad->compatibilityLines() : QStringList{};
        });
}

InputEngine::~InputEngine()
{
    shutdown();
}

void InputEngine::shutdown()
{
    if (m_shuttingDown)
        return;
    m_shuttingDown = true;
    m_started = false;

    // Disconnect before cancelling: editor notifications and synthesized
    // releases must not rearm monitoring or dispatch actions during teardown.
    disconnect(m_config, nullptr, this, nullptr);
    if (m_hotkeys)
        disconnect(m_hotkeys, nullptr, this, nullptr);
    disconnect(m_bindingEditor.get(), nullptr, this, nullptr);
    disconnect(m_runtime.get(), nullptr, this, nullptr);
    disconnect(m_mouse.get(), nullptr, this, nullptr);
    for (const auto& pad : m_pads)
        disconnect(pad.get(), nullptr, this, nullptr);
    if (m_gameInput)
        disconnect(m_gameInput.get(), nullptr, this, nullptr);

    clearPendingCandidate();
    stopNavRepeat();
    m_runtime->cancelAll();
    m_legacyViewFallbackHeld.clear();
    m_heldKeyTriggers.clear();
    m_bindingEditor->cancelCapture();
    m_bindingEditor->cancelTriggerCapture();

    // Join producers while every consumer member is alive. In particular,
    // MouseHookDevice::stop() synchronously releases held mouse buttons;
    // waiting for its member destructor would outlive the repeat state.
    m_mouse->stop();
    if (m_gameInput)
        m_gameInput->shutdown();

    // The HidHide fix watch reads m_sonyPad; stop it and release our handle
    // to the elevated helper (the helper itself finishes on its own).
    if (m_fixWatch)
        m_fixWatch->stop();
    if (m_fixProcess) {
        CloseHandle(static_cast<HANDLE>(m_fixProcess));
        m_fixProcess = nullptr;
    }

    // The raw backend pointers alias m_pads; null them before the pads die
    // so nothing that runs later can reach a destroyed backend.
    m_activeBackend = nullptr;
    m_sonyPad = nullptr;
    m_xinputPad = nullptr;
    m_winmmPad = nullptr;
    m_pads.clear();
}

void InputEngine::retranslate()
{
    m_bindingEditor->retranslate();
}

QObject* InputEngine::bindingEditor() const
{
    return m_bindingEditor.get();
}

QObject* InputEngine::mappingPresets() const
{
    return m_mappingPresets.get();
}

MappingPresetModel* InputEngine::mappingPresetsModel() const
{
    return m_mappingPresets.get();
}

void InputEngine::start()
{
    if (m_shuttingDown)
        return;
    if (m_db)
        m_db->seedDefaultBindings();
    m_started = true;   // reloadBindings() below syncs the mouse hook state
    reloadBindings();
    for (const auto& pad : m_pads)
        pad->start();
    m_gameInput->start();
    // Diagnostics only: reports main-thread stalls into the log so user
    // reports can correlate input hitches with slow backend calls (PerfTrace).
    new EventLoopStallMonitor(this);
}

void InputEngine::reloadBindings()
{
    m_runtime->reload();
    // cpo-p05: an installed preset table survives a reload of binding_overrides
    // (its content does not come from there), but the inherited tables every
    // other chain serves just changed - and so did the p03 bridge state. A
    // switch is a no-op unless a chain actually resolves differently now.
    switchResolvedPreset();
    applyMappingTables();
    emit mappingTablesChanged();
}

bool InputEngine::hasExplicitViewBinding(const QString& logicalProfile) const
{
    for (const auto& binding : m_runtime->effectiveBindings(
             QStringLiteral("controller"), logicalProfile)) {
        if (binding.trigger().controls.contains(ControlId::ViewBack))
            return true;
    }
    return false;
}

QString InputEngine::viewBackFallbackKey(const QString& logicalProfile) const
{
    const auto* logical = m_providers.registry().controller(logicalProfile);
    if (!logical)
        return {};
    for (const auto& attachment : logical->providers) {
        if (attachment.provider != ModernInput::ControllerProvider::XInput
            || !m_providers.allowsLegacyViewFallback(attachment.provider,
                                                     attachment.providerDeviceId, false))
            continue;
        // Strong identity is earned by endpoint/container evidence, never VID/PID.
        // Otherwise this is explicitly a source setting, not a physical-pad claim.
        return logical->confidence == ModernInput::IdentityConfidence::Strong
            ? QStringLiteral("controller:") + logicalProfile
            : QStringLiteral("source:") + attachment.providerDeviceId;
    }
    return {};
}

bool InputEngine::viewBackFallbackAvailable() const
{
    return !viewBackFallbackTarget().isEmpty();
}

QString InputEngine::viewBackFallbackTarget() const
{
    // Shared binding edits still show a specific controller in the selector.
    // The fallback belongs to that controller or slot, never the shared preset.
    return viewBackFallbackKey(m_bindingEditor->displayedControllerProfile());
}

bool InputEngine::viewBackFallbackEnabledFor(const QString& logicalProfile) const
{
    const QString key = viewBackFallbackKey(logicalProfile);
    return !key.isEmpty() && m_viewBackFallbackPolicies.value(key, true).toBool();
}

bool InputEngine::viewBackFallbackEnabled() const
{
    return viewBackFallbackEnabledFor(m_bindingEditor->displayedControllerProfile());
}

QString InputEngine::viewBackFallbackScope() const
{
    return m_bindingEditor->controllerName();
}

void InputEngine::setViewBackFallbackEnabled(bool enabled)
{
    const QString key = viewBackFallbackTarget();
    if (key.isEmpty() || viewBackFallbackEnabled() == enabled)
        return;
    QVariantMap policies = m_viewBackFallbackPolicies;
    if (enabled)
        policies.remove(key);
    else
        policies.insert(key, false);
    const QVariantMap previous = m_viewBackFallbackPolicies;
    m_config->setValue(ConfigKeys::InputViewBackCaptureFallback, policies);
    if (!m_config->save())
        m_config->setValue(ConfigKeys::InputViewBackCaptureFallback, previous);
}

void InputEngine::applyViewBackFallbackPolicies()
{
    const QVariantMap next = m_config->value(ConfigKeys::InputViewBackCaptureFallback).toMap();
    for (const auto& logical : m_providers.registry().controllers()) {
        const QString key = viewBackFallbackKey(logical.logicalId);
        if (key.isEmpty()
            || m_viewBackFallbackPolicies.value(key, true).toBool() == next.value(key, true).toBool())
            continue;
        const QString group = QStringLiteral("controller");
        const QStringList down = m_runtime->downControls(group, logical.logicalId);
        // A policy change is a route boundary: an old tap/hold must never finish
        // after the setting changes. Other controllers and native Share routes survive.
        m_runtime->invalidateGestureStateFor(group, logical.logicalId);
        for (const QString& control : down)
            m_runtime->armReleaseGate(group, logical.logicalId, control);
        m_legacyViewFallbackHeld.remove(logical.logicalId);
        if (m_pending.source
            && canonicalProfile(m_pending.source, m_pending.fingerprint) == logical.logicalId) {
            if (!m_pending.released)
                m_runtime->armReleaseGate(group, logical.logicalId, m_pending.controlId);
            clearPendingCandidate();
        }
        if (m_navRepeat.routeProfile() == logical.logicalId)
            stopNavRepeat();
    }
    m_viewBackFallbackPolicies = next;
    emit viewBackFallbackChanged();
}

void InputEngine::setGameInputFocusController(ModernInput::GameInputFocusController* controller)
{
    m_gameInputFocus = controller;
    // The router already exists (created in the constructor) and its runtime
    // session has not started yet: the app installs the controller before
    // start(), which is what the router's own precondition asks for.
    if (m_gameInput)
        m_gameInput->setFocusController(controller);
}

// cpo-o06e: the release handoff's source. "Held" means a control the engine has
// seen pressed and not yet released, tracked from the raw edges
// (input/HeldControlTracker.h) — never a re-interpretation: the thresholds and
// deadzones that produced those edges stay with the backend that published them.
ModernInput::NeutralHandoffSample InputEngine::sampleNeutralPadState() const
{
    ModernInput::NeutralHandoffSample sample;
    sample.attachedDevices = m_held.presentDevices();
    sample.heldControls = m_held.heldCount();
    sample.heldSummary =
        m_held.heldControls(ModernInput::kNeutralHandoffSummaryLimit).join(QStringLiteral(", "));
    sample.overlayActionsQuiesced = m_overlayReleaseActive;
    return sample;
}

void InputEngine::setOverlayReleaseActive(bool active)
{
    if (m_overlayReleaseActive == active)
        return;
    m_overlayReleaseActive = active;
    if (!active)
        return;
    // The overlay input path goes quiet the moment the close starts — the same
    // three cancellations the context switches use, so no navigation repeat and
    // no pending gesture can still fire an action into the window that is going
    // away. The PHYSICAL state keeps being tracked, because the handoff is
    // waiting for exactly that release, and nothing is ever pushed into the game.
    stopNavRepeat();
    m_runtime->cancelAll();
    m_legacyViewFallbackHeld.clear();
    qInfo() << "Input: overlay input quiesced - a close is waiting for a neutral controller";
}

void InputEngine::setOverlayVisible(bool visible)
{
    if (m_overlayVisible == visible)
        return;
    m_overlayVisible = visible;
    if (!visible)
        m_playbackActive = false;
    else
        m_held.markHeldAsStale();   // pre-open holds must not stall the close
    // A held navigation button shouldn't keep firing into the window we just
    // left — stop any in-flight repeat when the focus context switches.
    stopNavRepeat();
    m_runtime->cancelAll();
    m_legacyViewFallbackHeld.clear();
    qInfo() << "Input: overlay capture"
            << (visible ? "active — routing controller to overlay only"
                        : "inactive — global triggers only");
}

void InputEngine::setDesktopFocused(bool focused)
{
    if (m_desktopFocused == focused)
        return;
    m_desktopFocused = focused;
    // A gesture started while GameHQ owned the pad must not finish after the
    // window changed hands: a Cross held in the gallery could otherwise fire
    // desktop.confirm — or worse, desktop.bulk_toggle — into whatever has
    // focus now. Same contract as setOverlayVisible/setPlaybackActive.
    stopNavRepeat();
    m_runtime->cancelAll();
    m_legacyViewFallbackHeld.clear();
}

void InputEngine::setPlaybackActive(bool active)
{
    if (m_playbackActive == active)
        return;
    m_playbackActive = active;
    stopNavRepeat();
    m_runtime->cancelAll();
    m_legacyViewFallbackHeld.clear();
}

void InputEngine::cancelNavigationRepeat()
{
    stopNavRepeat();
}

void InputEngine::setLastInput(const QString& text)
{
    if (m_lastInput == text)
        return;
    m_lastInput = text;
    qInfo() << "Input:" << text;
    emit lastInputChanged();
}

void InputEngine::beginInput(const QString& text)
{
    // Detection and dispatch are separate events. The old action must not look
    // like this press's result while a tap/hold is pending or unbound.
    m_bindingEditor->setLastFiredAction({});
    setLastInput(text);
}

void InputEngine::setControllerStatus(const QString& text)
{
    if (m_controllerStatus == text)
        return;
    m_controllerStatus = text;
    emit controllerStatusChanged();
}

void InputEngine::setControllerWarning(const QString& text, bool fixAvailable)
{
    if (m_controllerWarning == text && m_controllerFixAvailable == fixAvailable)
        return;
    m_controllerWarning = text;
    m_controllerFixAvailable = fixAvailable;
    emit controllerWarningChanged();
}

bool InputEngine::anyBackendConnected() const
{
    return m_sonyConnected || m_xinputConnected || m_winmmConnected;
}

// The pre-0.7.3 hold threshold lived under `input.share_hold_ms`. Carry a real
// override across once and never look again; a user who never changed it has
// nothing to carry, and inventing an override for them would freeze today's
// default into their config.
void InputEngine::migrateLegacyHoldSetting()
{
    const auto migrated = GestureTiming::migratedHoldMs(
        !m_config->isDefault(ConfigKeys::InputDefaultHoldMs),
        !m_config->isDefault(ConfigKeys::InputShareHoldMs),
        m_config->value(ConfigKeys::InputShareHoldMs, 2000).toInt());
    if (!migrated)
        return;
    m_config->setValue(ConfigKeys::InputDefaultHoldMs, *migrated);
    m_config->resetValue(ConfigKeys::InputShareHoldMs);
    qInfo() << "Input: migrated hold threshold" << *migrated
            << "ms from input.share_hold_ms";
}

void InputEngine::applyGestureTiming()
{
    const auto timing = GestureTiming::fromValues(
        m_config->value(ConfigKeys::InputDefaultHoldMs, 2000).toInt(),
        m_config->value(ConfigKeys::InputMultiTapIntervalMs, 300).toInt(),
        m_config->value(ConfigKeys::InputChordWindowMs, 300).toInt());
    m_runtime->setDefaultHoldMs(timing.defaultHoldMs);
    m_runtime->setTiming(timing);
    const QString description = GestureTiming::describe(timing);
    if (description == m_lastTimingDescription)
        return;
    m_lastTimingDescription = description;
    qInfo() << "Input: gesture timing —" << description;
    InputDiagnostics::instance().setGestureTiming(description);
}
