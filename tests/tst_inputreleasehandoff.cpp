// cpo-o06e at the input layer: the release handoff's SOURCE.
//
// The overlay never reads a device. It asks InputEngine, and these cases pin down
// what that answer is made of:
//
//   * "held" is tracked from the raw edges the backends publish, not from what
//     routed — a press that fired no action still counts, because the physical
//     state is what the game would inherit;
//   * a device that goes away takes its held controls with it, so a handoff can
//     never wait for a controller that is no longer able to deliver the release;
//   * while a close waits (setOverlayReleaseActive), presses stop producing
//     actions — no navigation, no capture — and the physical state keeps being
//     tracked, because the wait is observing exactly that release.
//
// What this does NOT claim: anything about a real game's reception. That is the
// physical acceptance work; here the engine's half of the contract is fixed.
#include "config/ConfigManager.h"
#include "config/ConfigKeys.h"
#include "input/BindingEditorModel.h"
#include "input/BindingRuntime.h"
#include "input/DualSenseDevice.h"
#include "input/InputEngine.h"
#include "input/XInputDevice.h"
#include "input/WinMMDevice.h"
#include "input/MappingPresetModel.h"
#include "input/MappingAssignmentResolver.h"
#include "gameinput/GameInputRouter.h"
#include "storage/CaptureDatabase.h"

#include <QTemporaryDir>
#include <QTest>
#include <QSignalSpy>
#include <QTimer>

using namespace ModernInput;

namespace {
quint32 buttonBit(Gamepad::Button button)
{
    return 1u << button;
}
}  // namespace

// The production XInput edge publisher without loading the system DLL — the same
// double the preset-switch suite drives — plus the raw press/release seam every
// backend publishes through, so the test can name the control it is holding.
class SyntheticXInput final : public XInputDevice
{
public:
    using XInputDevice::XInputDevice;
    void buttons(quint32 mask) { setSlotState(0, mask, true); }
    void buttonsForSlot(int slot, quint32 mask) { setSlotState(slot, mask, true); }
    void press(const QString& controlId) { publishControlPressed(controlId, profile()); }
    void release(const QString& controlId) { publishControlReleased(controlId, profile()); }
};

class SyntheticSony final : public DualSenseDevice
{
public:
    void arrive() { emit connected(true); }
    void leave() { emit connected(false); }
    ControlId::DeviceProfile profile() const override
    {
        return {QStringLiteral("Sony Raw Input"), QStringLiteral("sony.native-share"),
                ControlId::ControllerFamily::PlayStation, QStringLiteral("Native DualSense"),
                QStringLiteral("054c:0ce6"), QStringLiteral("sony-native-endpoint")};
    }
    void press(const QString& control) { publishControlPressed(control, profile()); }
    void release(const QString& control) { publishControlReleased(control, profile()); }
};

class SyntheticWinMM final : public WinMMDevice
{
public:
    QString endpoint;
    QString modelFingerprint;
    ControlId::DeviceProfile profile() const override
    {
        return {QStringLiteral("WinMM joystick"), QStringLiteral("winmm.slot0"),
                ControlId::ControllerFamily::PlayStation, QStringLiteral("Synthetic WinMM"),
                modelFingerprint, endpoint};
    }
    void arrive() { emit connected(true); }
    void edge(bool down, const QString& control)
    {
        if (down) publishControlPressed(control, profile());
        else publishControlReleased(control, profile());
    }
};

class InputReleaseHandoffTest : public QObject
{
    Q_OBJECT

private slots:
    void init();
    void cleanup();

    void rawEdgesDecideWhatIsHeld();
    void aDeviceThatGoesAwayCannotHoldAnything();
    void suppressionStopsActionsAndKeepsTracking();
    void bufferedSystemTapsDoNotSwallowTheNextTap();
    void inactiveProviderReleaseClosesItsSystemCycle();
    void delayedMirrorAfterReleaseDoesNotToggleAgain();
    void activeReleaseCancelsBufferedMirror();
    void viewFallbackCanBeDisabledWithoutChangingNativeShareOrAnotherXbox();
    void viewFallbackPolicyCancelsInFlightGestures();
    void viewFallbackPersistsAcrossReconnect();
    void bufferedViewTapReleasesItsCaptureAlias();
    void nativeGesturesSurvivePromotion_data();
    void nativeGesturesSurvivePromotion();
    void interleavedBackKeepsTheOriginalGesture_data();
    void interleavedBackKeepsTheOriginalGesture();
    void nativeReleaseAfterPromotionDoesNotStick();
    void nativeDisconnectCancelsAndReconnectStartsFresh();
    void independentControllersDoNotSuppressEachOther();
    void gameInputAndSonyDeliverOneAction_data();
    void gameInputAndSonyDeliverOneAction();
    void nativeShareUsesTheAssignedControllerAndGamePresets();
    void realBoundariesStillCancelNativeGestures_data();
    void realBoundariesStillCancelNativeGestures();
    void promotionStillCancelsOrdinaryNavigation();
    void newInputClearsThePreviousAction();

private:
    BindingRuntime& rt() { return *engine->m_runtime; }
    void pinXInputProfile();
    SyntheticSony* addSony();
    void promoteXbox(SyntheticSony* sony);

    std::unique_ptr<QTemporaryDir> dir;
    std::unique_ptr<ConfigManager> config;
    std::unique_ptr<CaptureDatabase> db;
    std::unique_ptr<InputEngine> engine;
    SyntheticXInput* pad = nullptr;
    QString profile;
};

void InputReleaseHandoffTest::init()
{
    dir = std::make_unique<QTemporaryDir>();
    QVERIFY(dir->isValid());
    config = std::make_unique<ConfigManager>(dir->filePath("config.json"));
    db = std::make_unique<CaptureDatabase>(dir->filePath("test.db"));
    QVERIFY(db->open());
    QVERIFY(db->clearAllBindingOverrides());
    engine = std::make_unique<InputEngine>(config.get(), db.get(), nullptr);

    auto synthetic = std::make_unique<SyntheticXInput>();
    pad = synthetic.get();
    engine->m_xinputPad = pad;
    engine->attachGamepad(std::move(synthetic), QStringLiteral("Synthetic XInput"));
    pad->buttons(0);
    pad->setKnownDeviceIdentity(0, "endpoint-a", "2dc8:6001");
    engine->observeLegacyBackend(pad, pad->profile());
    profile = engine->canonicalProfile(pad, QStringLiteral("xinput.slot0"));
    QVERIFY(!profile.isEmpty());

    engine->activateBackend(pad, QStringLiteral("test setup"));
    QCOMPARE(engine->m_activeBackend, static_cast<Gamepad*>(pad));
    rt().reload();
    engine->m_lastControllerRoute = profile;

    pad->buttons(0);   // settle: nothing held when a case starts
    QCOMPARE(engine->sampleNeutralPadState().heldControls, 0);
}

void InputReleaseHandoffTest::cleanup()
{
    engine.reset();
    db.reset();
    config.reset();
    dir.reset();
}

void InputReleaseHandoffTest::rawEdgesDecideWhatIsHeld()
{
    ModernInput::NeutralHandoffSample sample = engine->sampleNeutralPadState();
    QCOMPARE(sample.heldControls, 0);
    QVERIFY(sample.heldSummary.isEmpty());
    QVERIFY(!sample.overlayActionsQuiesced);
    QVERIFY(sample.attachedDevices >= 1);

    // A press through the production XInput publisher: the engine sees the edge
    // whoever published it.
    pad->buttons(buttonBit(Gamepad::Cross));
    sample = engine->sampleNeutralPadState();
    QCOMPARE(sample.heldControls, 1);
    const QString publishedId = sample.heldSummary;
    // Canonical GameHQ control id — never a device path or a serial.
    QVERIFY2(publishedId.startsWith(QStringLiteral("gamepad.")), qPrintable(publishedId));
    // Neutral by the shared definition only once it is released — and only for
    // the sample the handoff's own poll would take (quiesced input path).
    ModernInput::NeutralHandoffSample asHandoffSees = sample;
    asHandoffSees.overlayActionsQuiesced = true;
    const ModernInput::NeutralHandoffDecision held = decideNeutralHandoff(asHandoffSees);
    QVERIFY(!held.neutral);
    QVERIFY2(held.reason.contains(publishedId), qPrintable(held.reason));
    pad->buttons(0);
    QCOMPARE(engine->sampleNeutralPadState().heldControls, 0);

    // Two held at once, published by name so the ids are spelled out: the
    // handoff waits for BOTH releases, and the summary names what it waits for.
    pad->press(ControlId::FaceSouth);
    pad->press(ControlId::ShoulderLeft);
    sample = engine->sampleNeutralPadState();
    QCOMPARE(sample.heldControls, 2);
    QVERIFY2(sample.heldSummary.contains(ControlId::FaceSouth), qPrintable(sample.heldSummary));
    QVERIFY2(sample.heldSummary.contains(ControlId::ShoulderLeft), qPrintable(sample.heldSummary));

    pad->release(ControlId::ShoulderLeft);
    sample = engine->sampleNeutralPadState();
    QCOMPARE(sample.heldControls, 1);
    QCOMPARE(sample.heldSummary, ControlId::FaceSouth);

    pad->release(ControlId::FaceSouth);
    sample = engine->sampleNeutralPadState();
    QCOMPARE(sample.heldControls, 0);
    sample.overlayActionsQuiesced = true;   // what the handoff's next poll sees
    QVERIFY(decideNeutralHandoff(sample).neutral);
}

void InputReleaseHandoffTest::aDeviceThatGoesAwayCannotHoldAnything()
{
    pad->buttons(buttonBit(Gamepad::Cross));
    QCOMPARE(engine->sampleNeutralPadState().heldControls, 1);

    // The controller disappears mid-hold. It can no longer deliver the release,
    // so a close waiting for neutral must not be made to wait for a ghost.
    engine->removeLegacyBackend(pad, QString());

    const ModernInput::NeutralHandoffSample sample = engine->sampleNeutralPadState();
    QCOMPARE(sample.heldControls, 0);
    QVERIFY(sample.heldSummary.isEmpty());
}

void InputReleaseHandoffTest::suppressionStopsActionsAndKeepsTracking()
{
    // Baseline: with no close in flight a press is delivered as usual.
    const QString idle = engine->lastInput();
    pad->buttons(buttonBit(Gamepad::Cross));
    const QString delivered = engine->lastInput();
    QVERIFY2(delivered != idle, qPrintable(delivered));
    pad->buttons(0);

    // A close starts waiting: the overlay input path goes quiet.
    engine->setOverlayReleaseActive(true);
    QVERIFY(engine->sampleNeutralPadState().overlayActionsQuiesced);

    pad->buttons(buttonBit(Gamepad::Cross));
    QCOMPARE(engine->lastInput(), delivered);   // no action fired ...
    QCOMPARE(engine->sampleNeutralPadState().heldControls, 1);   // ... but it IS held
    QVERIFY(!decideNeutralHandoff(engine->sampleNeutralPadState()).neutral);

    // The release still arrives, which is the whole point: the wait can see it.
    pad->buttons(0);
    const ModernInput::NeutralHandoffSample released = engine->sampleNeutralPadState();
    QCOMPARE(released.heldControls, 0);
    QVERIFY(decideNeutralHandoff(released).neutral);

    // Delivery resumes once the close is done with the pad. A DIFFERENT control,
    // so the assertion cannot pass by repetition.
    engine->setOverlayReleaseActive(false);
    QVERIFY(!engine->sampleNeutralPadState().overlayActionsQuiesced);
    pad->buttons(buttonBit(Gamepad::L1));
    QVERIFY2(engine->lastInput() != delivered, qPrintable(engine->lastInput()));
    pad->buttons(0);
}

void InputReleaseHandoffTest::bufferedSystemTapsDoNotSwallowTheNextTap()
{
    QSignalSpy toggles(engine.get(), &InputEngine::overlayToggleRequested);
    // A candidate tap already released before its 250 ms confirmation.
    // Replay must close BOTH the recognizer and capability-router cycles.
    InputEngine::PendingPress pending;
    pending.source = pad;
    pending.controlId = ControlId::Guide;
    pending.fingerprint = pad->profile().fingerprint;
    pending.family = int(pad->profile().family);
    pending.released = true;
    engine->replayPendingPress(pending);
    QCOMPARE(toggles.count(), 1);
    for (int i = 0; i < 3; ++i) {
        pad->press(ControlId::Guide);
        pad->release(ControlId::Guide);
        QCOMPARE(toggles.count(), i + 2);
    }
}

void InputReleaseHandoffTest::inactiveProviderReleaseClosesItsSystemCycle()
{
    QSignalSpy toggles(engine.get(), &InputEngine::overlayToggleRequested);
    pad->press(ControlId::Guide);
    engine->activateBackend(nullptr, QStringLiteral("test provider transition"));
    pad->release(ControlId::Guide);
    QCOMPARE(toggles.count(), 0); // cancelled gesture must not finish on switch
    engine->activateBackend(pad, QStringLiteral("test provider restored"));
    pad->press(ControlId::Guide);
    pad->release(ControlId::Guide);
    QCOMPARE(toggles.count(), 1);
}

void InputReleaseHandoffTest::delayedMirrorAfterReleaseDoesNotToggleAgain()
{
    auto synthetic = std::make_unique<SyntheticWinMM>();
    auto* mirror = synthetic.get();
    mirror->endpoint = QStringLiteral("endpoint-a"); // Proven same endpoint, not a timing guess.
    engine->m_winmmPad = mirror;
    engine->attachGamepad(std::move(synthetic), QStringLiteral("Synthetic WinMM"));
    mirror->arrive();
    QSignalSpy toggles(engine.get(), &InputEngine::overlayToggleRequested);
    pad->press(ControlId::Guide);
    pad->release(ControlId::Guide);
    QCOMPARE(toggles.count(), 1);
    // Raw press is over 100 ms old, but its release just arrived. This is
    // the logged Sony/WinMM sequence that previously scheduled a ghost tap.
    engine->m_backendLastControlMs[pad] = engine->m_controllerClock.elapsed() - 160;
    mirror->edge(true, ControlId::Guide);
    mirror->edge(false, ControlId::Guide);
    QVERIFY(!engine->m_pending.source);
    QCOMPARE(engine->m_activeBackend, static_cast<Gamepad*>(pad));
    QCOMPARE(toggles.count(), 1);

    // A genuine fallback after silence remains usable, including rapid taps.
    engine->m_backendLastControlMs[pad] = engine->m_controllerClock.elapsed() - 1500;
    engine->m_backendLastReleaseMs[pad][ControlId::Guide] =
        engine->m_controllerClock.elapsed() - 1400;
    engine->m_systemControlReleases[profile + QChar(0x1f) + ControlId::Guide].timeMs =
        engine->m_controllerClock.elapsed() - 1400;
    mirror->edge(true, ControlId::Guide);
    mirror->edge(false, ControlId::Guide);
    QCOMPARE(toggles.count(), 2);
    mirror->edge(true, ControlId::Guide);
    mirror->edge(false, ControlId::Guide);
    QCOMPARE(toggles.count(), 3);
}

void InputReleaseHandoffTest::activeReleaseCancelsBufferedMirror()
{
    auto synthetic = std::make_unique<SyntheticWinMM>();
    auto* mirror = synthetic.get();
    mirror->endpoint = QStringLiteral("endpoint-a");
    engine->m_winmmPad = mirror;
    engine->attachGamepad(std::move(synthetic), QStringLiteral("Synthetic WinMM"));
    mirror->arrive();
    QSignalSpy toggles(engine.get(), &InputEngine::overlayToggleRequested);

    pad->press(ControlId::Guide);
    engine->m_backendLastControlMs[pad] = engine->m_controllerClock.elapsed() - 160;
    mirror->edge(true, ControlId::Guide);
    mirror->edge(false, ControlId::Guide);
    QVERIFY(!engine->m_pending.source); // Capability pairing bypasses ordinary promotion.
    QCOMPARE(toggles.count(), 1); // A correlated participant closed the one cycle.

    // The original late release cannot complete the already closed cycle again.
    pad->release(ControlId::Guide);
    QCOMPARE(toggles.count(), 1);
    QTest::qWait(300);
    QVERIFY(!engine->m_pending.source);
    QCOMPARE(engine->m_activeBackend, static_cast<Gamepad*>(pad));
    QCOMPARE(toggles.count(), 1);
    pad->press(ControlId::Guide);
    pad->release(ControlId::Guide);
    QCOMPARE(toggles.count(), 2);
}

void InputReleaseHandoffTest::pinXInputProfile()
{
    engine->m_bindingEditor->setControllerSpecific(false);
    auto selected = pad->profile();
    selected.fingerprint = profile;
    engine->m_bindingEditor->setControllerProfile(selected);
    engine->m_bindingEditor->setControllerSpecific(true);
    QVERIFY(engine->viewBackFallbackAvailable());
}

void InputReleaseHandoffTest::viewFallbackCanBeDisabledWithoutChangingNativeShareOrAnotherXbox()
{
    QSignalSpy shots(engine.get(), &InputEngine::screenshotRequested);
    pinXInputProfile();
    const QString displayedTarget = engine->viewBackFallbackTarget();
    engine->m_bindingEditor->setControllerSpecific(false);
    QVERIFY(engine->m_bindingEditor->pinnedProfile().isEmpty());
    QVERIFY(engine->viewBackFallbackAvailable());
    QCOMPARE(engine->viewBackFallbackTarget(), displayedTarget);
    QVERIFY(engine->viewBackFallbackEnabled());
    pad->press(ControlId::ViewBack);
    pad->release(ControlId::ViewBack);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 1, 1000);

    engine->setViewBackFallbackEnabled(false);
    pad->press(ControlId::ViewBack);
    pad->release(ControlId::ViewBack);
    QTest::qWait(350);
    QCOMPARE(shots.count(), 1);

    auto syntheticSony = std::make_unique<SyntheticSony>();
    auto* sony = syntheticSony.get();
    engine->m_sonyPad = sony;
    engine->attachGamepad(std::move(syntheticSony), QStringLiteral("Native Sony"));
    sony->arrive();
    engine->activateBackend(sony, QStringLiteral("native Share test"));
    sony->press(ControlId::Capture);
    sony->release(ControlId::Capture);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 2, 1000);

    // Another actual XInput source, without any shared physical identity.
    pad->buttonsForSlot(1, 0);
    pad->setKnownDeviceIdentity(1, QStringLiteral("endpoint-unrelated"), QStringLiteral("045e:028e"));
    engine->observeLegacyBackend(pad, pad->profileForSlot(1));
    engine->activateBackend(pad, QStringLiteral("other Xbox test"));
    pad->buttonsForSlot(1, buttonBit(Gamepad::Share));
    pad->buttonsForSlot(1, 0);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 3, 1000);

    // An explicit View binding remains effective even with fallback off.
    QVERIFY(db->upsertBindingOverride({QStringLiteral("controller"), profile,
        QStringLiteral("global.save_replay"), 1, ControlId::ViewBack,
        QStringLiteral("press"), 0, false, 1}));
    rt().reload();
    engine->m_mappingChains.clear();
    QSignalSpy replays(engine.get(), &InputEngine::replayRequested);
    pad->press(ControlId::ViewBack);
    pad->release(ControlId::ViewBack);
    QCOMPARE(replays.count(), 1);
    QCOMPARE(shots.count(), 3);
}

void InputReleaseHandoffTest::viewFallbackPolicyCancelsInFlightGestures()
{
    pinXInputProfile();
    rt().setDefaultHoldMs(250);
    QSignalSpy shots(engine.get(), &InputEngine::screenshotRequested);
    QSignalSpy replays(engine.get(), &InputEngine::replayRequested);
    pad->press(ControlId::ViewBack);
    QVERIFY(engine->m_legacyViewFallbackHeld.contains(profile));
    engine->setViewBackFallbackEnabled(false);
    QTest::qWait(320);
    pad->release(ControlId::ViewBack);
    QCOMPARE(shots.count(), 0);
    QCOMPARE(replays.count(), 0);
    QVERIFY(!rt().releaseGateArmed(QStringLiteral("controller"), profile, ControlId::Capture));

    // Enabling while Back is down cannot turn its release into a screenshot.
    pad->press(ControlId::ViewBack);
    engine->setViewBackFallbackEnabled(true);
    pad->release(ControlId::ViewBack);
    QCOMPARE(shots.count(), 0);
    pad->press(ControlId::ViewBack);
    QTRY_COMPARE_WITH_TIMEOUT(replays.count(), 1, 1000);
    pad->release(ControlId::ViewBack);
    QCOMPARE(shots.count(), 0);
    pad->press(ControlId::ViewBack);
    pad->release(ControlId::ViewBack);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 1, 1000);
}

void InputReleaseHandoffTest::viewFallbackPersistsAcrossReconnect()
{
    pinXInputProfile();
    engine->setViewBackFallbackEnabled(false);
    const QString policyKey = engine->viewBackFallbackKey(profile);
    ConfigManager reloaded(dir->filePath("config.json"));
    QVERIFY(reloaded.load());
    QCOMPARE(reloaded.value(ConfigKeys::InputViewBackCaptureFallback).toMap().value(policyKey).toBool(), false);

    engine->removeLegacyBackend(pad, QStringLiteral("xinput.slot0"));
    engine->observeLegacyBackend(pad, pad->profile());
    QCOMPARE(engine->canonicalProfile(pad, QStringLiteral("xinput.slot0")), profile);
    QVERIFY(!engine->viewBackFallbackEnabled());
    QSignalSpy shots(engine.get(), &InputEngine::screenshotRequested);
    pad->press(ControlId::ViewBack);
    pad->release(ControlId::ViewBack);
    QTest::qWait(350);
    QCOMPARE(shots.count(), 0);
    engine->setViewBackFallbackEnabled(true);
    pad->press(ControlId::ViewBack);
    pad->release(ControlId::ViewBack);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 1, 1000);
}

void InputReleaseHandoffTest::bufferedViewTapReleasesItsCaptureAlias()
{
    pinXInputProfile();
    QSignalSpy shots(engine.get(), &InputEngine::screenshotRequested);
    InputEngine::PendingPress pending;
    pending.source = pad;
    pending.controlId = ControlId::ViewBack;
    pending.fingerprint = pad->profile().fingerprint;
    pending.family = int(pad->profile().family);
    pending.released = true;
    engine->replayPendingPress(pending);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 1, 1000);
    QVERIFY(!engine->m_legacyViewFallbackHeld.contains(profile));
    pad->press(ControlId::ViewBack);
    pad->release(ControlId::ViewBack);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 2, 1000);
}

SyntheticSony* InputReleaseHandoffTest::addSony()
{
    auto owner = std::make_unique<SyntheticSony>();
    auto* sony = owner.get();
    engine->m_sonyPad = sony;
    engine->attachGamepad(std::move(owner), QStringLiteral("Native Sony"));
    sony->arrive();
    return sony;
}

void InputReleaseHandoffTest::promoteXbox(SyntheticSony* sony)
{
    // Exercise the production promotion path with a silent ordinary source.
    engine->m_backendLastControlMs[sony] = engine->m_controllerClock.elapsed() - 1500;
    pad->press(ControlId::ViewBack);
    pad->release(ControlId::ViewBack);
    QCOMPARE(engine->m_activeBackend, static_cast<Gamepad*>(pad));
}

void InputReleaseHandoffTest::nativeGesturesSurvivePromotion_data()
{
    QTest::addColumn<QString>("control");
    QTest::addColumn<int>("gesture"); // 0 tap, 1 hold, 2 double tap
    QTest::addColumn<int>("promotion"); // 0 none, 1 before, 2 held, 3 after release
    for (int promotion = 0; promotion < 4; ++promotion) {
        for (int gesture = 0; gesture < 3; ++gesture)
            QTest::newRow(qPrintable(QStringLiteral("Share-%1-promotion-%2").arg(gesture).arg(promotion)))
                << ControlId::Capture << gesture << promotion;
        QTest::newRow(qPrintable(QStringLiteral("Guide-tap-promotion-%1").arg(promotion)))
            << ControlId::Guide << 0 << promotion;
    }
    QTest::newRow("Guide-hold-promotion") << ControlId::Guide << 1 << 2;
}

void InputReleaseHandoffTest::nativeGesturesSurvivePromotion()
{
    QFETCH(QString, control);
    QFETCH(int, gesture);
    QFETCH(int, promotion);
    pinXInputProfile();
    engine->setViewBackFallbackEnabled(false);
    auto* sony = addSony();
    // Ordinary Sony navigation initially owns the role. Native buttons alone
    // must neither require that role nor change it back after Xbox promotion.
    sony->press(ControlId::FaceWest);
    sony->release(ControlId::FaceWest);
    QCOMPARE(engine->m_activeBackend, static_cast<Gamepad*>(sony));
    QSignalSpy shots(engine.get(), &InputEngine::screenshotRequested);
    QSignalSpy replays(engine.get(), &InputEngine::replayRequested);
    QSignalSpy overlays(engine.get(), &InputEngine::overlayToggleRequested);
    QSignalSpy desktops(engine.get(), &InputEngine::desktopWindowToggleRequested);
    if (promotion == 1) promoteXbox(sony);
    sony->press(control);
    if (promotion == 2) promoteXbox(sony);
    if (gesture == 1) {
        // The real shipped 2000ms threshold fires while the control is held;
        // waited for, not slept past (aud3-b2).
        if (control == ControlId::Capture)
            QTRY_COMPARE_WITH_TIMEOUT(replays.count(), 1, 6000);
        else
            QTRY_COMPARE_WITH_TIMEOUT(desktops.count(), 1, 6000);
    }
    sony->release(control);
    if (promotion == 3) promoteXbox(sony);
    if (gesture == 2) {
        QTest::qWait(40);
        sony->press(control);
        sony->release(control);
    }
    QTest::qWait(350);
    QCOMPARE(shots.count(), control == ControlId::Capture && gesture == 0 ? 1 : 0);
    QCOMPARE(replays.count(), control == ControlId::Capture && gesture == 1 ? 1 : 0);
    QCOMPARE(overlays.count(), gesture == 2 || (control == ControlId::Guide && gesture == 0) ? 1 : 0);
    QCOMPARE(desktops.count(), control == ControlId::Guide && gesture == 1 ? 1 : 0);
    const QString route = engine->canonicalProfile(sony, sony->profile().fingerprint);
    QVERIFY(rt().downControls(QStringLiteral("controller"), route).isEmpty());
    if (promotion) QCOMPARE(engine->m_activeBackend, static_cast<Gamepad*>(pad));
}

void InputReleaseHandoffTest::interleavedBackKeepsTheOriginalGesture_data()
{
    QTest::addColumn<int>("gesture");
    QTest::newRow("tap") << 0;
    QTest::newRow("hold2000") << 1;
    QTest::newRow("double-tap") << 2;
}

void InputReleaseHandoffTest::interleavedBackKeepsTheOriginalGesture()
{
    QFETCH(int, gesture);
    pinXInputProfile();
    engine->setViewBackFallbackEnabled(false);
    auto* sony = addSony();
    sony->press(ControlId::FaceWest);
    sony->release(ControlId::FaceWest);
    QSignalSpy shots(engine.get(), &InputEngine::screenshotRequested);
    QSignalSpy replays(engine.get(), &InputEngine::replayRequested);
    QSignalSpy overlays(engine.get(), &InputEngine::overlayToggleRequested);
    sony->press(ControlId::Capture);
    QTest::qWait(140);
    pad->press(ControlId::ViewBack);
    QVERIFY(engine->m_pending.source == pad);
    QTest::qWait(40);
    if (gesture != 1) sony->release(ControlId::Capture);
    pad->release(ControlId::ViewBack);
    QTRY_COMPARE_WITH_TIMEOUT(engine->m_activeBackend, static_cast<Gamepad*>(pad), 600);
    if (gesture == 1) {
        QTRY_COMPARE_WITH_TIMEOUT(replays.count(), 1, 2300);
        sony->release(ControlId::Capture);
    } else if (gesture == 2) {
        sony->press(ControlId::Capture);
        sony->release(ControlId::Capture);
    }
    QTest::qWait(350);
    QCOMPARE(shots.count(), gesture == 0 ? 1 : 0);
    QCOMPARE(replays.count(), gesture == 1 ? 1 : 0);
    QCOMPARE(overlays.count(), gesture == 2 ? 1 : 0);
}

void InputReleaseHandoffTest::nativeReleaseAfterPromotionDoesNotStick()
{
    pinXInputProfile();
    engine->setViewBackFallbackEnabled(false);
    auto* sony = addSony();
    sony->press(ControlId::FaceWest);
    sony->release(ControlId::FaceWest);
    QSignalSpy shots(engine.get(), &InputEngine::screenshotRequested);
    sony->press(ControlId::Capture);
    promoteXbox(sony);
    sony->release(ControlId::Capture);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 1, 700);
    sony->release(ControlId::Capture); // A late duplicate is not another tap.
    sony->press(ControlId::Capture);
    sony->release(ControlId::Capture);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 2, 700);
    const QString route = engine->canonicalProfile(sony, sony->profile().fingerprint);
    QVERIFY(rt().downControls(QStringLiteral("controller"), route).isEmpty());
}

void InputReleaseHandoffTest::nativeDisconnectCancelsAndReconnectStartsFresh()
{
    auto* sony = addSony();
    rt().setDefaultHoldMs(250);
    QSignalSpy shots(engine.get(), &InputEngine::screenshotRequested);
    QSignalSpy replays(engine.get(), &InputEngine::replayRequested);
    sony->press(ControlId::Capture);
    sony->leave();
    QTest::qWait(400);
    QCOMPARE(shots.count(), 0);
    QCOMPARE(replays.count(), 0);
    sony->arrive();
    sony->press(ControlId::Capture);
    sony->release(ControlId::Capture);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 1, 700);
    sony->press(ControlId::Capture);
    QTRY_COMPARE_WITH_TIMEOUT(replays.count(), 1, 700);
    sony->release(ControlId::Capture);
    QTest::qWait(350);
    QCOMPARE(shots.count(), 1);
}

void InputReleaseHandoffTest::independentControllersDoNotSuppressEachOther()
{
    auto* sony = addSony();
    auto owner = std::make_unique<SyntheticWinMM>();
    auto* other = owner.get();
    other->endpoint = QStringLiteral("different-physical-endpoint");
    other->modelFingerprint = QStringLiteral("054c:0ce6");
    engine->m_winmmPad = other;
    engine->attachGamepad(std::move(owner), QStringLiteral("Second Sony controller"));
    other->arrive();
    // Same VID/PID, family and arrival time still prove no shared identity.
    const QString firstRoute = engine->canonicalProfile(sony, sony->profile().fingerprint);
    const QString otherRoute = engine->canonicalProfile(other, other->profile().fingerprint);
    QVERIFY(firstRoute != otherRoute);
    QSignalSpy shots(engine.get(), &InputEngine::screenshotRequested);
    sony->press(ControlId::Capture);
    other->edge(true, ControlId::Capture);
    sony->release(ControlId::Capture);
    other->edge(false, ControlId::Capture);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 2, 700);
}

void InputReleaseHandoffTest::gameInputAndSonyDeliverOneAction_data()
{
    QTest::addColumn<bool>("modernFirst");
    QTest::newRow("GameInput-first-Sony-release") << true;
    QTest::newRow("Sony-first-GameInput-release") << false;
}

void InputReleaseHandoffTest::gameInputAndSonyDeliverOneAction()
{
    QFETCH(bool, modernFirst);
    pinXInputProfile();
    engine->setViewBackFallbackEnabled(false);
    auto* sony = addSony();
    sony->press(ControlId::FaceWest);
    sony->release(ControlId::FaceWest);
    ProviderObservation observation;
    observation.provider = ControllerProvider::GameInput;
    observation.providerDeviceId = QStringLiteral("modern-sony");
    observation.endpointId = QStringLiteral("sony-native-endpoint");
    observation.capabilities = ControllerCapability::SystemShare | ControllerCapability::Guide;
    observation.controls = {ControlId::Capture, ControlId::Guide};
    const QString logical = engine->m_providers.registry().observe(observation);
    QCOMPARE(logical, engine->canonicalProfile(sony, sony->profile().fingerprint));
    engine->configureLogicalProfile(logical);
    const auto modern = [&](bool pressed) {
        const auto routed = engine->m_providers.capabilityRouter().route(
            {logical, ControllerProvider::GameInput, ControllerCapability::SystemShare,
             ControlId::Capture, pressed, quint64(engine->m_controllerClock.elapsed())});
        if (!routed.accepted) return;
        if (pressed) engine->m_gameInput->systemControlPressed(ControlId::Capture, logical, QStringLiteral("DualSense"));
        else engine->m_gameInput->systemControlReleased(ControlId::Capture, logical, QStringLiteral("DualSense"));
    };
    QSignalSpy shots(engine.get(), &InputEngine::screenshotRequested);
    if (modernFirst) { modern(true); sony->press(ControlId::Capture); }
    else { sony->press(ControlId::Capture); modern(true); }
    promoteXbox(sony);
    if (modernFirst) { sony->release(ControlId::Capture); modern(false); }
    else { modern(false); sony->release(ControlId::Capture); }
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 1, 700);
    // The participant's fresh cycle must work, without a ghost held button.
    sony->press(ControlId::Capture);
    sony->release(ControlId::Capture);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 2, 700);
}

void InputReleaseHandoffTest::nativeShareUsesTheAssignedControllerAndGamePresets()
{
    auto* sony = addSony();
    const QString logical = engine->canonicalProfile(sony, sony->profile().fingerprint);
    const auto rows = [](const QString& action) {
        QVector<MappingPresetRow> result;
        for (const QString& id : {QStringLiteral("global.screenshot"), QStringLiteral("global.save_replay")})
            result.append({id, 1, id == action ? ControlId::Capture : QString(), QStringLiteral("tap"), 0, id != action, 1});
        result.append({QStringLiteral("global.toggle_overlay"), 2, {}, QStringLiteral("tap"), 0, true, 2});
        return result;
    };
    const QString controller = db->createMappingPreset(QStringLiteral("controller"), QStringLiteral("Native replay"), rows(QStringLiteral("global.save_replay")));
    const QString game = db->createMappingPreset(QStringLiteral("controller"), QStringLiteral("Game screenshot"), rows(QStringLiteral("global.screenshot")));
    QVERIFY(!controller.isEmpty() && !game.isEmpty());
    QVERIFY(db->setMappingAssignment(QStringLiteral("controller"), QStringLiteral("controller"), logical, controller));
    engine->refreshResolvedPreset();
    QSignalSpy shots(engine.get(), &InputEngine::screenshotRequested);
    QSignalSpy replays(engine.get(), &InputEngine::replayRequested);
    sony->press(ControlId::Capture);
    promoteXbox(sony);
    sony->release(ControlId::Capture);
    QTRY_COMPARE_WITH_TIMEOUT(replays.count(), 1, 700);
    QCOMPARE(shots.count(), 0);
    QCOMPARE(rt().installedPresetId(QStringLiteral("controller"), logical), controller);

    const QString gamePath = dir->filePath(QStringLiteral("game.exe"));
    QVERIFY(db->setMappingAssignment(QStringLiteral("controller"), QStringLiteral("game"),
        MappingAssignmentResolver::canonicalGameKey(gamePath), game));
    engine->setRunningGameKey(gamePath);
    sony->press(ControlId::Capture);
    sony->release(ControlId::Capture);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 1, 700);
    QCOMPARE(replays.count(), 1);
    QCOMPARE(rt().installedPresetId(QStringLiteral("controller"), logical), game);
}

void InputReleaseHandoffTest::realBoundariesStillCancelNativeGestures_data()
{
    QTest::addColumn<int>("boundary");
    QTest::newRow("overlay") << 0;
    QTest::newRow("desktop-focus") << 1;
    QTest::newRow("playback") << 2;
    QTest::newRow("mapping-reload") << 3;
    QTest::newRow("release-handoff") << 4;
    QTest::newRow("shutdown") << 5;
}

void InputReleaseHandoffTest::realBoundariesStillCancelNativeGestures()
{
    QFETCH(int, boundary);
    auto* sony = addSony();
    rt().setDefaultHoldMs(250);
    QSignalSpy shots(engine.get(), &InputEngine::screenshotRequested);
    QSignalSpy replays(engine.get(), &InputEngine::replayRequested);
    sony->press(ControlId::Capture);
    switch (boundary) {
    case 0: engine->setOverlayVisible(true); break;
    case 1: engine->setDesktopFocused(true); break;
    case 2: engine->setPlaybackActive(true); break;
    case 3: engine->reloadBindings(); break;
    case 4: engine->setOverlayReleaseActive(true); break;
    case 5: engine->shutdown(); break;
    }
    QTest::qWait(400);
    sony->release(ControlId::Capture);
    QTest::qWait(350);
    QCOMPARE(shots.count(), 0);
    QCOMPARE(replays.count(), 0);
}

void InputReleaseHandoffTest::promotionStillCancelsOrdinaryNavigation()
{
    auto* sony = addSony();
    engine->setOverlayVisible(true); // Does not require a foreground desktop window.
    QSignalSpy steps(engine.get(), &InputEngine::overlayNavigateVertical);
    sony->press(ControlId::DpadDown);
    QVERIFY(engine->m_navRepeat.tick()->isActive());
    promoteXbox(sony);
    QVERIFY(!engine->m_navRepeat.tick()->isActive());
    const int after = steps.count();
    QTest::qWait(300);
    QCOMPARE(steps.count(), after);
    sony->release(ControlId::DpadDown);
}

void InputReleaseHandoffTest::newInputClearsThePreviousAction()
{
    auto* sony = addSony();
    engine->dispatchAction(QStringLiteral("global.screenshot"), {}, QStringLiteral("keyboard"));
    const QString oldAction = engine->m_bindingEditor->lastFiredAction();
    QSignalSpy shots(engine.get(), &InputEngine::screenshotRequested);
    sony->press(ControlId::Capture);
    QCOMPARE(engine->lastInput(), QStringLiteral("Share pressed"));
    QVERIFY(engine->m_bindingEditor->lastFiredAction() != oldAction);
    QCOMPARE(shots.count(), 0);
    sony->release(ControlId::Capture);
    QTRY_COMPARE_WITH_TIMEOUT(shots.count(), 1, 700);
    QCOMPARE(engine->m_bindingEditor->lastFiredAction(), oldAction);
    sony->press(ControlId::FaceWest); // An unbound input also clears stale results.
    QVERIFY(engine->m_bindingEditor->lastFiredAction() != oldAction);
    sony->release(ControlId::FaceWest);
}

QTEST_MAIN(InputReleaseHandoffTest)
#include "tst_inputreleasehandoff.moc"
