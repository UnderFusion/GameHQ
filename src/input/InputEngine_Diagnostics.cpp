// InputEngine: diagnostics - the one-click export's routing, provider
// lifecycle and mapping evidence, the 3 s button probe, and the modern
// controller (GameInput) status surface. Split out of InputEngine.cpp
// (aud3-s3); the class itself is declared in InputEngine.h.
#include "input/InputEngine.h"

#include "gameinput/GameInputFocusController.h"
#include "input/GameInputRouter.h"
#include "input/DualSenseDevice.h"
#include "input/Gamepad.h"
#include "input/InputDiagnostics.h"
#include "input/SelectiveRawHidFallback.h"
#include "input/WinMMDevice.h"
#include "input/XInputDevice.h"

#include <QClipboard>
#include <QDebug>
#include <QGuiApplication>
#include <QTimer>
#include <QVariantMap>

// ---------------------------------------------------------------- cpo-x01
// The one-click export's routing evidence: which provider serves the logical
// controller, how the current route's identity is treated, whether a candidate
// press is being held, and what the arbitration suppressed. Pushed at routing
// transitions, and from the press path at most once per kRoutingPushThrottleMs.
//
// Provider-local facts only: the engine never states that two providers see
// the same physical device - that question belongs to cpo-c03b and is open.
void InputEngine::publishControllerRouting()
{
    const qint64 now = m_controllerClock.elapsed();
    m_lastRoutingPushMs = now;
    QStringList lines;
    QString routeProfile;
    if (m_activeBackend) {
        auto profile = m_activeBackend->profile();
        routeProfile = canonicalProfile(m_activeBackend, profile.fingerprint);
    }
    if (routeProfile.isEmpty()) {
        lines << QStringLiteral("route identity: no controller route");
    } else {
        const auto* logical = m_providers.registry().controller(routeProfile);
        const bool durable = logical
            && logical->confidence == ModernInput::IdentityConfidence::Strong;
        lines << (durable
                      ? QStringLiteral("route identity: durable controller id (strong confidence)")
                      : QStringLiteral("route identity: legacy slot (weak or unknown confidence)"));
    }
    if (m_pending.source) {
        lines << QStringLiteral("candidate press held: %1 via %2 (%3 ms)")
                     .arg(m_pending.controlId, backendDisplayName(m_pending.source))
                     .arg(now - m_pending.pressedMs);
    }
    QStringList ages;
    const QVector<Gamepad*> legacyBackends{m_sonyPad, m_xinputPad, m_winmmPad};
    for (Gamepad* pad : legacyBackends) {
        if (!pad || !backendConnected(pad))
            continue;
        const auto lastIt = m_backendLastControlMs.constFind(pad);
        ages << (lastIt == m_backendLastControlMs.cend()
                     ? QStringLiteral("%1 never").arg(backendDisplayName(pad))
                     : QStringLiteral("%1 %2 s").arg(backendDisplayName(pad),
                             QString::number(double(now - *lastIt) / 1000.0, 'f', 1)));
    }
    if (!ages.isEmpty())
        lines << QStringLiteral("provider last-control ages: ") + ages.join(QStringLiteral(", "));
    lines << QStringLiteral("events dropped inside the mirror window: %1").arg(m_mirrorWindowDrops);
    lines << QStringLiteral("candidate presses held for confirmation: %1").arg(m_candidateRuns);

    InputDiagnostics::instance().setControllerRouting(
        m_activeBackend ? backendDisplayName(m_activeBackend) : QStringLiteral("none"),
        m_lastBackendSwitchReason, lines);
}

void InputEngine::traceProviderLifecycle(const QString& event)
{
    const QString context = QStringLiteral("overlay=%1 releasing=%2 held=%3 attached=%4 policy=%5 runtime=%6")
        .arg(m_overlayVisible).arg(m_overlayReleaseActive).arg(m_held.heldCount())
        .arg(m_gameInputFocus && m_gameInputFocus->policyAttached())
        .arg(m_gameInputFocus ? m_gameInputFocus->focusModeName() : QStringLiteral("none"),
             m_gameInput ? m_gameInput->runtimeStatus() : QStringLiteral("none"));
    auto& diag = InputDiagnostics::instance();
    diag.noteProviderTransition(event, QStringLiteral("summary"), {}, {}, {}, {}, {}, context);
    for (const auto& controller : m_providers.registry().controllers()) {
        for (const auto& attachment : controller.providers) {
            diag.noteProviderTransition(event, QString::number(int(attachment.provider)),
                attachment.providerDeviceId, controller.logicalId, controller.containerId,
                controller.endpointId, controller.topologyRoot,
                QStringLiteral("model=%1 evidence=%2 %3").arg(controller.modelFingerprint)
                    .arg(int(attachment.evidence)).arg(context));
        }
    }
}

// The mapping half of the one-click export: the current winner per tracked
// route, the running game context, and the assignment rows the resolver had to
// skip. Profiles and target keys are identity strings, so InputDiagnostics
// hashes them - this method never formats raw values itself.
void InputEngine::publishMappingDiagnostics()
{
    QVector<InputDiagnostics::MappingChainSnapshot> chains;
    chains.reserve(m_mappingChains.size());
    for (auto it = m_mappingChains.cbegin(); it != m_mappingChains.cend(); ++it) {
        const MappingChainState& state = it.value();
        chains.append({state.group, state.profile, state.source, state.presetId,
                       state.owned, state.fingerprint});
    }
    QVector<InputDiagnostics::StaleAssignmentSnapshot> stale;
    const auto reports = m_assignmentResolver->staleReports();
    stale.reserve(reports.size());
    for (const MappingAssignmentResolver::StaleAssignment& report : reports) {
        stale.append({report.deviceGroup, report.targetKind, report.targetKey,
                      report.presetId, report.reason});
    }
    InputDiagnostics::instance().setMappingState(m_runningGameKey, chains, stale);
}

void InputEngine::startButtonProbe()
{
    if (m_probeRunning)
        return;
    InputDiagnostics::instance().startProbe();
    ModernInput::SelectiveRawHidFallback::instance().beginProbe();
    if (m_sonyPad)
        m_sonyPad->beginButtonProbe();
    m_probeRunning = true;
    m_probeStatus = QStringLiteral("Press the button now — recording for 3 seconds…");
    emit probeStatusChanged();
    // The summary is read slightly after the window closes so the last events
    // are in; the backends notice expiry themselves on their next event.
    QTimer::singleShot(InputDiagnostics::kProbeDurationMs + 200, this, [this] {
        m_probeRunning = false;
        auto& rawFallback = ModernInput::SelectiveRawHidFallback::instance();
        rawFallback.endProbe();
        const QString rawSummary = rawFallback.probeSummary();
        const QString backendSummary = InputDiagnostics::instance().probeSummary();
        m_probeStatus = rawSummary.startsWith(QLatin1String("No event was received"))
            ? backendSummary + QStringLiteral(" ") + rawSummary
            : backendSummary + QStringLiteral("; ") + rawSummary;
        emit probeStatusChanged();
    });
}

QString InputEngine::modernControllerStatus() const
{
    return m_gameInput ? m_gameInput->runtimeStatus() : QStringLiteral("Unavailable");
}

QString InputEngine::modernControllerSummary() const
{
    return m_gameInput ? m_gameInput->controllerSummary()
                       : QStringLiteral("No modern controller reported");
}

bool InputEngine::modernLayoutWarning() const
{
    return m_gameInput && m_gameInput->layoutWarning();
}

QVariantList InputEngine::modernLayoutWarnings() const
{
    QVariantList result;
    if (!m_gameInput)
        return result;
    for (const auto& warning : m_gameInput->layoutWarnings()) {
        QVariantMap item;
        item.insert(QStringLiteral("logicalId"), warning.logicalId);
        item.insert(QStringLiteral("displayName"), warning.displayName);
        item.insert(QStringLiteral("assignments"), warning.staleAssignments);
        item.insert(QStringLiteral("description"), warning.staleAssignments.isEmpty()
            ? QStringLiteral("No saved assignments use the previous extra-button layout. "
                             "Confirmation enables the current layout without remapping buttons.")
            : QStringLiteral("Reassign after confirmation: %1. Confirmation does not remap "
                             "these old button IDs.")
                  .arg(warning.staleAssignments.join(QStringLiteral(", "))));
        result.append(item);
    }
    return result;
}

void InputEngine::copyControllerCompatibilityReport() const
{
    if (m_gameInput && QGuiApplication::clipboard())
        QGuiApplication::clipboard()->setText(m_gameInput->compatibilityReport(
            m_sonyPad ? m_sonyPad->compatibilityLines() : QStringList{}));
}

void InputEngine::confirmModernControllerLayout(const QString& logicalId)
{
    if (!m_gameInput)
        return;
    if (m_gameInput->confirmLayout(logicalId)) {
        qInfo() << "Input: extra-button layout confirmed for" << logicalId;
        emit modernControllerChanged();
    }
}
