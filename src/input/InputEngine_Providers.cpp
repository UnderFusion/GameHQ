// InputEngine: controller provider delivery - legacy backend attachment and
// registry bookkeeping, the shared Capture/Guide capability routing, and the
// press/release path from a legacy backend into the arbitration and the
// binding runtime. Split out of InputEngine.cpp (aud3-s3); the class itself is
// declared in InputEngine.h. Backend arbitration lives in
// InputEngine_Arbitration.cpp.
#include "input/InputEngine.h"
#include "input/InputEngine_Internal.h"

#include "input/BindingEditorModel.h"
#include "input/BindingRuntime.h"
#include "input/ControlId.h"
#include "input/ControllerArbitration.h"
#include "input/ControllerIdentity.h"
#include "input/DualSenseDevice.h"
#include "input/Gamepad.h"
#include "input/InputDiagnostics.h"
#include "input/MappingPresetMaterializer.h"
#include "input/WinMMDevice.h"
#include "input/XInputDevice.h"

using InputEngineInternal::kRoutingPushThrottleMs;
using InputEngineInternal::legacyDeviceKey;

void InputEngine::attachGamepad(std::unique_ptr<Gamepad> pad, const QString& displayName)
{
    Gamepad* raw = pad.get();
    // cpo-o06e: a backend exists = a device the handoff may have to wait for.
    m_held.noteDevicePresent(legacyDeviceKey(raw));
    connect(raw, &Gamepad::inputInterrupted, this, [this, raw](const QString& fingerprint) {
        if (m_pending.source == raw && m_pending.fingerprint == fingerprint)
            clearPendingCandidate();
        cancelLostController(canonicalProfile(raw, fingerprint));
    });
    connect(raw, &Gamepad::controlPressed, this, &InputEngine::onControlPressed);
    connect(raw, &Gamepad::controlReleased, this, &InputEngine::onControlReleased);
    connect(raw, &Gamepad::connected, this, [this, raw, displayName](bool c) {
        if (raw == m_sonyPad)
            m_sonyConnected = c;
        else if (raw == m_xinputPad)
            m_xinputConnected = c;
        else if (raw == m_winmmPad)
            m_winmmConnected = c;

        if (raw != m_xinputPad) {
            if (c)
                observeLegacyBackend(raw, raw->profile());
            else
                removeLegacyBackend(raw);
        }
        if (!c) {
            m_backendLastControlMs.remove(raw);
            m_backendLastReleaseMs.remove(raw);
            m_backendCandidateFirstMs.remove(raw);
            if (m_pending.source == raw)
                clearPendingCandidate();
        }
        if (raw == m_xinputPad)
            updateXInputIdentity();
        updateActiveBackend();
        updateWinMMStandby();
        if (!c && !anyBackendConnected())
            setLastInput(displayName + QStringLiteral(" disconnected"));
    });
    m_pads.push_back(std::move(pad));
}

ModernInput::ControllerProvider InputEngine::providerFor(const Gamepad* pad) const
{
    if (pad == m_sonyPad)
        return ModernInput::ControllerProvider::SonyRaw;
    if (pad == m_xinputPad)
        return ModernInput::ControllerProvider::XInput;
    return ModernInput::ControllerProvider::WinMM;
}

// Report (or refresh) a connected legacy backend's attachment in the shared
// registry. The fingerprint doubles as the provider device id; when it
// changes (XInput slot → correlated hardware identity) the old attachment is
// replaced so the registry never holds a stale one.
void InputEngine::observeLegacyBackend(Gamepad* pad,
                                       const ControlId::DeviceProfile& profile)
{
    if (profile.fingerprint.isEmpty())
        return;
    m_held.noteDevicePresent(legacyDeviceKey(pad, profile.fingerprint));
    const QString previousLogical = m_providers.registry().logicalIdFor(
        providerFor(pad), profile.fingerprint);

    ModernInput::ControllerCapabilities capabilities =
        ModernInput::ControllerCapability::StandardControls;
    if (pad == m_sonyPad) {
        // DualSense/DS4 report a true Create/Share and the PS button.
        capabilities |= ModernInput::ControllerCapability::SystemShare;
        capabilities |= ModernInput::ControllerCapability::Guide;
    } else if (pad == m_xinputPad) {
        // Standard XInput has no Share; Guide arrives via ordinal 100.
        capabilities |= ModernInput::ControllerCapability::Guide;
    } else if (profile.family == ControlId::ControllerFamily::PlayStation) {
        // WinMM with the Sony button order carries Share and PS.
        capabilities |= ModernInput::ControllerCapability::SystemShare;
        capabilities |= ModernInput::ControllerCapability::Guide;
    }
    QStringList rekeyReleases;
    const QString logicalId = m_providers.observeLegacy(
        providerFor(pad), profile.fingerprint, profile.modelFingerprint,
        profile.displayName, capabilities, &rekeyReleases,
        profile.endpointId, profile.containerId, profile.deviceRoot);
    // The release of a button held across the change arrives under the new id;
    // the old route would hold it forever and fire its hold.
    if (previousLogical != logicalId)
        cancelLostController(previousLogical);
    for (const QString& control : rekeyReleases) {
        m_runtime->release(QStringLiteral("controller"), previousLogical, control);
    }
    m_legacyObservedIds[pad].insert(profile.fingerprint);
    configureLogicalProfile(logicalId,
                            previousLogical == logicalId ? QStringList{}
                                                         : QStringList{previousLogical});
    if (previousLogical != logicalId)
        traceProviderLifecycle(QStringLiteral("legacy-observed"));
}

void InputEngine::removeLegacyBackend(Gamepad* pad, const QString& providerDeviceId)
{
    QSet<QString> observed = m_legacyObservedIds.value(pad);
    if (!providerDeviceId.isEmpty())
        observed.intersect(QSet<QString>{providerDeviceId});
    for (const QString& id : observed) {
        // cpo-o06e: anything this controller was holding is gone with it: a
        // handoff must never wait for a device that can no longer send a
        // release. Other controllers of the same backend keep theirs.
        m_held.noteDeviceGone(legacyDeviceKey(pad, id));
        const QString logicalId = canonicalProfile(pad, id);
        // A disconnect cancels, rather than completes, a native tap or hold.
        // Its physical state is gone even when another backend remains active.
        cancelLostController(logicalId);
        const QString prefix = logicalId + QChar(0x1f);
        m_systemControlOrigins.remove(prefix + ControlId::Capture);
        m_systemControlOrigins.remove(prefix + ControlId::Guide);
        m_systemControlReleases.remove(prefix + ControlId::Capture);
        m_systemControlReleases.remove(prefix + ControlId::Guide);
        m_providers.removeLegacy(providerFor(pad), id);
        m_legacyObservedIds[pad].remove(id);
    }
    if (m_legacyObservedIds.value(pad).isEmpty()) {
        m_legacyObservedIds.remove(pad);
        m_held.noteDeviceGone(legacyDeviceKey(pad));
    }
    traceProviderLifecycle(QStringLiteral("legacy-removed"));
    pruneStaleControllers();
}

void InputEngine::pruneStaleControllers()
{
    if (m_shuttingDown || m_mappingSwitchRunning)
        return;   // never reshape the tracked chains mid-switch or in teardown
    const QString controller = QStringLiteral("controller");
    const QString pinned = m_bindingEditor->pinnedProfile();
    const QString pendingProfile = m_pending.source
        ? canonicalProfile(m_pending.source, m_pending.fingerprint) : QString();
    const QStringList pruned = m_providers.registry().pruneUnreachable(
        [&](const QString& logicalId) {
            return logicalId == pinned || logicalId == m_lastControllerRoute
                || logicalId == pendingProfile
                || !m_runtime->downControls(controller, logicalId).isEmpty()
                || m_runtime->hasPendingGesture(controller, logicalId);
        });
    for (const QString& logicalId : pruned) {
        // t40: the runtime's per-route state for it, timers included, would
        // otherwise outlive every weak reconnect for the rest of the session.
        m_runtime->forgetRoute(controller, logicalId);
        m_profileMigrationAliases.remove(logicalId);
        m_legacyViewFallbackHeld.remove(logicalId);
        // Nothing can press this route again, so a table installed for it
        // would only be re-planned on every refresh forever.
        const auto chain = m_mappingChains.constFind(mappingChainKey(controller, logicalId));
        if (chain != m_mappingChains.cend()) {
            if (chain->owned)
                m_runtime->uninstallPresetTable(controller, logicalId);
            m_mappingChains.erase(chain);
        }
    }
}

QString InputEngine::canonicalProfile(Gamepad* pad, const QString& providerDeviceId) const
{
    const QString logicalId = m_providers.registry().logicalIdFor(
        providerFor(pad), providerDeviceId);
    return logicalId.isEmpty() ? providerDeviceId : logicalId;
}

void InputEngine::configureLogicalProfile(const QString& logicalId,
                                          const QStringList& migrationAliases)
{
    const auto* logical = m_providers.registry().controller(logicalId);
    if (!logical || logicalId.isEmpty())
        return;
    QStringList aliases = m_profileMigrationAliases.value(logicalId);
    for (const QString& alias : migrationAliases) {
        if (!alias.isEmpty() && !aliases.contains(alias))
            aliases.append(alias);
    }
    m_profileMigrationAliases.insert(logicalId, aliases);
    if (!logical->modelFingerprint.isEmpty())
        aliases.append(logical->modelFingerprint);
    for (const auto& attachment : logical->providers) {
        if (!attachment.providerDeviceId.isEmpty()
            && attachment.providerDeviceId != logicalId
            && !aliases.contains(attachment.providerDeviceId))
            aliases.append(attachment.providerDeviceId);
    }
    m_runtime->setProfileAliases(logicalId, aliases);
    // cpo-p03 migration bridge: the ordered chain is installed now; a durable
    // identity may materialize and prove it, a weak one keeps legacy resolution
    // and leaves no persistent state behind. The call is a memoized no-op on
    // the press path once the chain is settled.
    if (m_presetMaterializer) {
        const bool durable = logical->confidence == ModernInput::IdentityConfidence::Strong;
        (void)m_presetMaterializer->considerControllerChain(logicalId, durable);
    }
}

bool InputEngine::routeLegacySystemEdge(Gamepad* source,
                                        const QString& providerDeviceId,
                                        const QString& controlId, bool pressed)
{
    const QString logicalProfile = canonicalProfile(source, providerDeviceId);
    const QString key = logicalProfile + QChar(0x1f) + controlId;
    const auto provider = providerFor(source);
    const auto* logical = m_providers.registry().controller(logicalProfile);
    const auto recent = m_systemControlReleases.constFind(key);
    if (pressed && !m_systemControlOrigins.contains(key) && logical
        && logical->confidence == ModernInput::IdentityConfidence::Strong
        && recent != m_systemControlReleases.cend()
        && !recent->origin.participants.contains(provider)
        && m_controllerClock.elapsed() - recent->timeMs
               <= ControllerArbitration::BackendDuplicateWindowMs) {
        ++m_mirrorWindowDrops;
        return false;
    }
    const auto result = m_providers.routeLegacySystemEdge(
        provider, providerDeviceId, controlId, pressed,
        quint64(m_controllerClock.elapsed()));
    for (const QString& release : result.safeReleases)
        m_runtime->release(QStringLiteral("controller"),
                            canonicalProfile(source, providerDeviceId), release);
    if (result.accepted) {
        if (pressed)
            m_systemControlOrigins.insert(key, {provider, {provider}});
        else
            noteSystemControlReleased(logicalProfile, controlId, provider);
    } else if (pressed && result.duplicate) {
        const auto origin = m_systemControlOrigins.find(key);
        if (origin != m_systemControlOrigins.end())
            origin->participants.insert(provider);
    }
    return result.accepted;
}

void InputEngine::noteSystemControlReleased(const QString& logicalProfile,
                                            const QString& controlId,
                                            ModernInput::ControllerProvider provider)
{
    if (controlId != ControlId::Capture && controlId != ControlId::Guide)
        return;
    const QString key = logicalProfile + QChar(0x1f) + controlId;
    const auto origin = m_systemControlOrigins.find(key);
    const SystemControlOrigin initiatingProvider = origin == m_systemControlOrigins.end()
        ? SystemControlOrigin{provider, {provider}} : *origin;
    if (origin != m_systemControlOrigins.end())
        m_systemControlOrigins.erase(origin);
    m_systemControlReleases.insert(key, {initiatingProvider, m_controllerClock.elapsed()});
}

void InputEngine::restampSystemControlRelease(const QString& logicalProfile,
                                              const QString& controlId)
{
    const auto release = m_systemControlReleases.find(logicalProfile + QChar(0x1f) + controlId);
    if (release != m_systemControlReleases.end())
        release->timeMs = m_controllerClock.elapsed();
}

void InputEngine::releaseControllerControl(const QString& logicalProfile, const QString& controlId)
{
    const QString group = QStringLiteral("controller");
    m_runtime->release(group, logicalProfile, controlId);
    if (controlId == ControlId::ViewBack) {
        // Clear the synthetic release gate too after a policy/mapping boundary,
        // even when its held marker was cancelled by that boundary.
        if (m_legacyViewFallbackHeld.remove(logicalProfile)
            || m_runtime->releaseGateArmed(group, logicalProfile, ControlId::Capture))
            m_runtime->release(group, logicalProfile, ControlId::Capture);
        else
            noteAliasedCaptureReleased(logicalProfile);
    }
}

void InputEngine::noteAliasedCaptureReleased(const QString& logicalProfile)
{
    // A native Share still held on this route owns its own release.
    if (!m_systemControlOrigins.contains(logicalProfile + QChar(0x1f) + ControlId::Capture))
        m_runtime->notePhysicalRelease(QStringLiteral("controller"), logicalProfile,
                                       ControlId::Capture);
}

void InputEngine::cancelLostController(const QString& logicalProfile)
{
    if (logicalProfile.isEmpty())
        return;
    m_runtime->cancelLostRoute(QStringLiteral("controller"), logicalProfile);
    m_legacyViewFallbackHeld.remove(logicalProfile);
    if (m_navRepeat.routeProfile() == logicalProfile)
        stopNavRepeat();
}

void InputEngine::updateWinMMStandby()
{
    if (!m_winmmPad)
        return;
    const QString model = m_winmmPad->profile().modelFingerprint;
    const bool servedElsewhere = !model.isEmpty() && m_sonyPad
        && ((m_sonyConnected && m_sonyPad->profile().modelFingerprint == model)
            || (m_xinputConnected && m_sonyPad->xinputClassIdentities().contains(model)));
    m_winmmPad->setStandby(servedElsewhere && m_activeBackend != m_winmmPad);
}

void InputEngine::updateXInputIdentity()
{
    if (!m_sonyPad || !m_xinputPad)
        return;
    const int slot = m_xinputPad->firstConnectedSlot();
    if (slot < 0) {
        for (int index = 0; index < 4; ++index)
            m_xinputPad->setKnownDeviceIdentity(index, {});
        return;
    }
    const QString fingerprint = ControllerIdentity::resolveXInputFingerprint(
        m_sonyPad->xinputClassEndpoints(), m_xinputPad->connectedSlotCount(), slot);
    const bool stable = !ControllerIdentity::isLegacySlotFingerprint(fingerprint);
    const QStringList models = m_sonyPad->xinputClassIdentities();
    m_xinputPad->setKnownDeviceIdentity(
        slot, stable ? fingerprint : QString(), models.size() == 1 ? models.front() : QString());
    // The fingerprint (slot → stable hardware identity or back) is also the
    // registry attachment id — refresh it so cross-provider correlation and
    // Share/Guide dedup key on the identity the pad currently reports.
    if (m_xinputConnected)
        observeLegacyBackend(m_xinputPad, m_xinputPad->profile());
    if (m_activeBackend == m_xinputPad) {
        auto profile = m_xinputPad->profile();
        profile.fingerprint = canonicalProfile(m_xinputPad, profile.fingerprint);
        m_bindingEditor->setControllerProfile(profile);
    }
}

void InputEngine::onControlPressed(const QString& controlId, int family,
                                   const QString&, const QString& fingerprint,
                                   const QString&)
{
    auto* source = qobject_cast<Gamepad*>(sender());
    if (!source || !backendConnected(source))
        return;
    // cpo-o06e: the raw edge, before any arbitration — a control the user holds
    // counts for the release handoff whether or not this press fires an action.
    m_held.notePressed(legacyDeviceKey(source, fingerprint), controlId);
    if (m_overlayReleaseActive)
        return;   // a close is waiting for neutral: no further actions fire
    const auto currentProfile = source->profile();
    if (currentProfile.fingerprint == fingerprint)
        observeLegacyBackend(source, currentProfile);

    // Genuine system capabilities have their own identity and deduplication.
    // A virtual Xbox navigation source cannot suppress a physical Share/Guide
    // press or take ownership of its release. View/Back stays on the ordinary
    // path, including its separately controlled compatibility alias.
    if (controlId == ControlId::Capture || controlId == ControlId::Guide) {
        deliverPress(source, controlId, family, fingerprint);
        return;
    }

    const qint64 now = m_controllerClock.elapsed();
    if (source != m_activeBackend) {
        // A polled mirror can arrive after the raw provider has already
        // released this control. Measure this same-control duplicate window
        // from the release as well as the press; otherwise a slow mirror is
        // buffered and replays a second toggle after candidate confirmation.
        const auto releases = m_backendLastReleaseMs.constFind(m_activeBackend);
        if (releases != m_backendLastReleaseMs.cend()) {
            const auto released = releases->constFind(controlId);
            if (released != releases->cend()
                && now - *released <= ControllerArbitration::BackendDuplicateWindowMs) {
                ++m_mirrorWindowDrops;
                return;
            }
        }
        const auto heldSince = m_activeHeldSinceMs.constFind(controlId);
        if (heldSince != m_activeHeldSinceMs.cend()
            && ControllerArbitration::repeatsHeldPress(*heldSince, now)) {
            ++m_mirrorWindowDrops;
            return;
        }
        const auto activeIt = m_backendLastControlMs.constFind(m_activeBackend);
        // Same fingerprint on a higher-priority backend = the same physical
        // pad reached us over a better path (Sony Raw Input and WinMM both
        // report VID:PID, so the DSX virtual pad matches across them); it may
        // upgrade without waiting out the silence threshold. XInput's slot
        // fingerprint never matches a VID:PID one, which is correct — a slot
        // proves nothing about physical identity.
        const bool higherPrioritySameDevice = m_activeBackend
            && backendPriority(source) > backendPriority(m_activeBackend)
            && !source->profile().fingerprint.isEmpty()
            && source->profile().fingerprint == m_activeBackend->profile().fingerprint;
        QString reason = QStringLiteral("control activity");
        if (activeIt != m_backendLastControlMs.cend()
            && !ControllerArbitration::backendMayTakeOver(
                true, *activeIt, now, higherPrioritySameDevice)) {
            // Inside the mirror window this event is a trailing duplicate of
            // a press the active backend already delivered. Holding it as a
            // candidate would replay it as a second action ~250 ms later
            // (the 0.7.3 double-navigation bug) — drop it outright. Only an
            // event past the window but before the takeover timeout can open
            // a candidate run.
            if (now - *activeIt <= ControllerArbitration::BackendDuplicateWindowMs) {
                // A trailing duplicate of a press the active backend already
                // delivered. Counted for the export, which is refreshed at most
                // once per kRoutingPushThrottleMs even while a mirrored remapper
                // keeps flooding this path.
                ++m_mirrorWindowDrops;
                if (m_lastRoutingPushMs < 0
                    || now - m_lastRoutingPushMs >= kRoutingPushThrottleMs)
                    publishControllerRouting();
                return;
            }
            if (!confirmCandidate(source, now, *activeIt)) {
                // Not proven yet — hold the press rather than drop it. If the
                // candidate turns out to be real it is delivered on promotion;
                // if the active backend answers, it was a mirror and dies.
                holdCandidatePress(source, controlId, family, fingerprint, now);
                return;
            }
            reason = QStringLiteral("sustained candidate");
        }
        activateBackend(source, reason);
        // A press held from this candidate's first event still counts: deliver
        // it before the one that confirmed the switch, in the order pressed.
        const PendingPress held = m_pending.source == source ? m_pending : PendingPress{};
        clearPendingCandidate();
        if (held.source)
            replayPendingPress(held);
    }
    // The active backend speaking is proof that a pending candidate press was
    // a mirror of it, not a failover in progress.
    if (m_pending.source && m_pending.source != source)
        clearPendingCandidate();
    m_backendLastControlMs.insert(source, now);
    m_activeHeldSinceMs.insert(controlId, now);
    deliverPress(source, controlId, family, fingerprint);
    // Opening a window or a menu can take longer than the mirror window. What
    // another backend reported meanwhile is handled next and is still a mirror.
    if (source == m_activeBackend)
        m_backendLastControlMs.insert(source, m_controllerClock.elapsed());
}

void InputEngine::deliverPress(Gamepad* source, const QString& controlId, int family,
                               const QString& fingerprint)
{
    const QString logicalProfile = canonicalProfile(source, fingerprint);
    // cpo-p05: a new logical route is a mapping boundary in itself. Resolve its
    // winner and, when that changes what serves, switch BEFORE this press is
    // delivered - so the press that revealed the route is already a press of
    // the new table, while every control still held on the old one is gated
    // until release.
    // cpo-p05: a new logical route is a mapping boundary in itself. Its winner
    // is planned and published BEFORE this press is dispatched - so the press
    // that revealed the route is already a press of the new table, while every
    // control still held on the old one is gated until release. The same shared
    // seam serves the legacy pad, GameInput and Raw-HID routes.
    ensureMappingRoute(logicalProfile);
    // Capture/Guide may also arrive through GameInput for the same physical
    // controller; the shared capability router guarantees exactly one edge.
    // A duplicate here means GameInput already delivered this press.
    if ((controlId == ControlId::Capture || controlId == ControlId::Guide)
        && !routeLegacySystemEdge(source, fingerprint, controlId, true))
        return;
    InputDiagnostics::instance().noteControl(controlId, backendDisplayName(source));
    // Which controls the pad genuinely delivers is only knowable by observation:
    // the editor uses it to warn about a button another app is intercepting.
    m_bindingEditor->noteObservedControl(controlId);
    auto editorProfile = source->profile();
    if (source == m_xinputPad) {
        for (int slot = 0; slot < 4; ++slot) {
            const auto slotProfile = m_xinputPad->profileForSlot(slot);
            if (slotProfile.fingerprint == fingerprint) {
                editorProfile = slotProfile;
                break;
            }
        }
    }
    editorProfile.fingerprint = logicalProfile;
    m_bindingEditor->setControllerProfile(editorProfile);
    if (controlId == ControlId::Guide)
        InputDiagnostics::instance().setGuideObserved(true);
    beginInput(ControlId::label(controlId, static_cast<ControlId::ControllerFamily>(family))
               + QStringLiteral(" pressed"));
    if (m_bindingEditor->captureInput(
            QStringLiteral("controller"), controlId,
            ControlId::label(controlId, static_cast<ControlId::ControllerFamily>(family))))
        return;
    // Diagnostics only: keep the paste showing the rows of the pad actually in
    // the user's hands, not just the shared controller table.
    m_runtime->setActiveProfile(QStringLiteral("controller"), logicalProfile);
    const bool handled = m_runtime->press(QStringLiteral("controller"), logicalProfile, controlId,
                                          primaryScope(), fallbackScope(),
                                          controlId == ControlId::Capture || controlId == ControlId::Guide);
    // XInput Back/View is now independently bindable. For profiles that have
    // no explicit View/Back pattern yet, preserve the historic built-in
    // Capture gestures as a capability fallback. As soon as the user binds
    // View/Back itself, that stable meaning wins and the alias is not entered.
    if (!handled && controlId == ControlId::ViewBack
        && m_providers.allowsLegacyViewFallback(
            providerFor(source), fingerprint, hasExplicitViewBinding(logicalProfile),
            viewBackFallbackEnabledFor(logicalProfile))) {
        if (m_runtime->press(QStringLiteral("controller"), logicalProfile,
                             ControlId::Capture, primaryScope(), fallbackScope()))
            m_legacyViewFallbackHeld.insert(logicalProfile);
    }
}

void InputEngine::onControlReleased(const QString& controlId, int, const QString&,
                                    const QString& fingerprint, const QString&)
{
    auto* source = qobject_cast<Gamepad*>(sender());
    // cpo-o06e: the raw release edge, before the confirmation/arbitration logic
    // — this is what lets a close's handoff observe the pad become neutral.
    if (source)
        m_held.noteReleased(legacyDeviceKey(source, fingerprint), controlId);
    if (source && backendConnected(source))
        m_backendLastReleaseMs[source].insert(controlId, m_controllerClock.elapsed());
    if (source && (controlId == ControlId::Capture || controlId == ControlId::Guide)) {
        if (backendConnected(source)
            && routeLegacySystemEdge(source, fingerprint, controlId, false)) {
            releaseControllerControl(canonicalProfile(source, fingerprint), controlId);
            stopNavRepeatOnRelease(controlId);
            restampSystemControlRelease(canonicalProfile(source, fingerprint), controlId);
        }
        return;
    }
    // A release for a press still waiting on confirmation is remembered, not
    // forwarded: the press has not been delivered yet, so there is nothing to
    // release. Recording it is what keeps a tap a tap — on promotion the pair
    // is replayed back to back and the runtime sees a short press, never a
    // hold it never was.
    if (m_pending.source && source == m_pending.source
        && controlId == m_pending.controlId) {
        m_pending.released = true;
        return;
    }
    if (source != m_activeBackend) {
        // cpo-p05: a route that is no longer the active backend can still be
        // the one holding a switch gate - a provider failover mid-press must
        // not leave that gate armed forever. Its real release closes it, and
        // nothing else travels from a backend that is not delivering input.
        // The physical bookkeeping is repaired with the same seam the active
        // path uses, gate or no gate: otherwise the recognizer would keep
        // believing the control is down and the NEXT switch would arm a phantom
        // gate that swallows the next press.
        const QString group = QStringLiteral("controller");
        const QString profile = canonicalProfile(source, fingerprint);
        m_runtime->clearReleaseGate(group, profile, controlId);
        m_runtime->notePhysicalRelease(group, profile, controlId);
        if (controlId == ControlId::ViewBack) {
            if (m_runtime->clearReleaseGate(group, profile, ControlId::Capture))
                m_runtime->notePhysicalRelease(group, profile, ControlId::Capture);
            else
                noteAliasedCaptureReleased(profile);
        }
        return;
    }
    m_activeHeldSinceMs.remove(controlId);
    const QString logicalProfile = canonicalProfile(source, fingerprint);
    releaseControllerControl(logicalProfile, controlId);
    stopNavRepeatOnRelease(controlId);
    if (backendConnected(source))
        m_backendLastReleaseMs[source].insert(controlId, m_controllerClock.elapsed());
}
