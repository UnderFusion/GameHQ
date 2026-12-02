gamehq_add_test(tst_controllerarbitration
    tst_controllerarbitration.cpp)

gamehq_add_test(tst_controlleridentity
    tst_controlleridentity.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ControllerIdentity.cpp")

gamehq_add_test(tst_xinputidentity
    tst_xinputidentity.cpp
    "${CMAKE_SOURCE_DIR}/src/input/Gamepad.h"
    "${CMAKE_SOURCE_DIR}/src/input/XInputDevice.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControllerIdentity.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/PerfTrace.cpp")
target_link_libraries(tst_xinputidentity PRIVATE gamehq_input_values)

gamehq_add_test(tst_sonyreportlayout
    tst_sonyreportlayout.cpp)

# aud3-p3: the direct-HID -> GUI hand-off queue. Pure: no device, no thread.
gamehq_add_test(tst_sonyreportqueue
    tst_sonyreportqueue.cpp
    "${CMAKE_SOURCE_DIR}/src/input/SonyReportQueue.cpp")

# cpo-c01/cpo-c02: one wired DualSense reaches GameHQ through the Sony HID,
# XInput and WinMM backends at once. Each backend normalizes raw buttons
# independently, so this drives the three pure mapping tables directly and
# asserts the same physical button always yields the same canonical control.
# Without it, gamepad.button.0 silently meant L2 on one API and the left stick
# click on another, and a saved binding matched only half the time.
gamehq_add_test(tst_providercontrolmap
    tst_providercontrolmap.cpp
    # Gamepad.h has no .cpp of its own, so AUTOMOC only sees its Q_OBJECT when
    # the header is listed here explicitly.
    "${CMAKE_SOURCE_DIR}/src/input/Gamepad.h"
    "${CMAKE_SOURCE_DIR}/src/input/WinMMDevice.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/XInputDevice.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DualSenseDevice.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DualSenseDevice_RawInputWindow.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DualSenseDevice_SourceArbitration.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DualSenseDevice_ReportDecoding.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/SonyHidReader.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/SonyReportQueue.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputRateMonitor.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/RawInputApi.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/HidCloakMonitor.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/SelectiveRawHidFallback.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/PerfTrace.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControllerIdentity.cpp")
target_link_libraries(tst_providercontrolmap PRIVATE gamehq_input_values user32 cfgmgr32 hid winmm)

gamehq_add_test(tst_inputratemonitor
    tst_inputratemonitor.cpp
    "${CMAKE_SOURCE_DIR}/src/input/InputRateMonitor.cpp")

# GameInput callback lifetime, bounded queue and Qt-thread handoff. Production
# loading is compilation-covered by GameHQ; this target drives the same wrapper
# through the deterministic fake API and never touches machine hardware.
gamehq_add_test(tst_gameinputwrapper
    tst_gameinputwrapper.cpp
    "${CMAKE_SOURCE_DIR}/src/gameinput/FakeGameInputApi.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputEventQueue.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputQtDispatcher.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputQtDispatcher.h"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputFocusController.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputFocusController.h"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputWrapper.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputWrapper.h")

# t35/A06: the queue-to-Qt hand-off stays bounded while the GUI thread stalls.
gamehq_add_test(tst_gameinputdelivery
    tst_gameinputdelivery.cpp
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputEventQueue.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputQtDispatcher.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputQtDispatcher.h")

# cpo-o06c: the GameInput focus policy has exactly one owner. This pins the
# application sequence the runtime sees (including the restore before a session
# goes away) against the fake runtime, with no desktop session or device.
gamehq_add_test(tst_gameinputfocus
    tst_gameinputfocus.cpp
    "${CMAKE_SOURCE_DIR}/src/gameinput/FakeGameInputApi.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputFocusController.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputFocusController.h"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp")

gamehq_add_test(tst_gameinputrouter
    tst_gameinputrouter.cpp
    "${CMAKE_SOURCE_DIR}/src/gameinput/FakeGameInputApi.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputEventQueue.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputQtDispatcher.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputQtDispatcher.h"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputWrapper.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputWrapper.h"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputFocusController.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputFocusController.h"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/GameInputRouter.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/GameInputRouter.h"
    "${CMAKE_SOURCE_DIR}/src/input/PhysicalControllerRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/CapabilityEventRouter.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ProviderIntegration.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresetRows.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingAssignments.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresetSources.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp")
target_link_libraries(tst_gameinputrouter PRIVATE
    gamehq_input_values gamehq_paths Qt6::Sql Qt6::Gui Qt6::Widgets)

gamehq_add_test(tst_gamepadcontrols
    tst_gamepadcontrols.cpp
    "${CMAKE_SOURCE_DIR}/src/input/Gamepad.h")
target_link_libraries(tst_gamepadcontrols PRIVATE gamehq_input_values)

gamehq_add_test(tst_physicalcontrollerregistry
    tst_physicalcontrollerregistry.cpp
    "${CMAKE_SOURCE_DIR}/src/input/PhysicalControllerRegistry.cpp")

# cpo-c03b investigation slice: the PnP container seam is the only new
# production unit. It has no callers yet by design (no correlation wiring until
# container equality with the GameInput side is proven), so it is compiled and
# tested on its own; the live half of the evidence comes from
# tools/spikes/pnp_container_probe.cpp on real hardware.
gamehq_add_test(tst_pnpdeviceapi
    tst_pnpdeviceapi.cpp
    "${CMAKE_SOURCE_DIR}/src/input/PnpDeviceApi.cpp")
target_link_libraries(tst_pnpdeviceapi PRIVATE cfgmgr32)

gamehq_add_test(tst_capabilityeventrouter
    tst_capabilityeventrouter.cpp
    "${CMAKE_SOURCE_DIR}/src/input/CapabilityEventRouter.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/PhysicalControllerRegistry.cpp")
target_link_libraries(tst_capabilityeventrouter PRIVATE gamehq_input_values)

# t25 cross-provider integration: shared registry + capability router across
# Sony Raw / GameInput / XInput / WinMM / Raw HID, exactly-one-edge dedup,
# identity upgrade, and the complete v3 standard-control map.
gamehq_add_test(tst_providerintegration
    tst_providerintegration.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ProviderIntegration.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/CapabilityEventRouter.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/PhysicalControllerRegistry.cpp")
target_link_libraries(tst_providerintegration PRIVATE gamehq_input_values)
target_include_directories(tst_providerintegration PRIVATE
    "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")

gamehq_add_test(tst_selectiverawhid
    tst_selectiverawhid.cpp
    "${CMAKE_SOURCE_DIR}/src/input/SelectiveRawHidFallback.cpp")
target_link_libraries(tst_selectiverawhid PRIVATE gamehq_input_values)

# Pure logic: bounded rings, probe window, privacy redaction, export layout.
gamehq_add_test(tst_inputdiagnostics
    tst_inputdiagnostics.cpp
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp")

# Drives the real DualSenseDevice through a fake RawInputApi. It links the
# Win32 implementation only because the production constructor references it;
# the fake overrides every call, so no test here touches the machine's devices.
gamehq_add_test(tst_rawinputflood
    tst_rawinputflood.cpp
    # Gamepad.h has no .cpp of its own, so AUTOMOC only sees its Q_OBJECT when
    # the header is listed here explicitly.
    "${CMAKE_SOURCE_DIR}/src/input/Gamepad.h"
    "${CMAKE_SOURCE_DIR}/src/input/DualSenseDevice.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DualSenseDevice_RawInputWindow.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DualSenseDevice_SourceArbitration.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DualSenseDevice_ReportDecoding.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/SonyHidReader.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/SonyReportQueue.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputRateMonitor.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/RawInputApi.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/HidCloakMonitor.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/SelectiveRawHidFallback.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControllerIdentity.cpp")
target_link_libraries(tst_rawinputflood PRIVATE gamehq_input_values user32 cfgmgr32 hid)

# WM_HOTKEY dispatch reentrancy: synthesized messages through the real native
# event filter. Registers real (exotic) chords, so it skips if the OS refuses.
gamehq_add_test(tst_hotkeyreentrancy
    tst_hotkeyreentrancy.cpp
    "${CMAKE_SOURCE_DIR}/src/input/HotkeyManager.cpp")
target_link_libraries(tst_hotkeyreentrancy PRIVATE user32)

# Lazy mouse-hook activation (GitHub stutter report): hook only while a mouse
# binding/capture needs it, idempotent lifecycle on a dedicated thread, held
# buttons released on stop. Installs a real WH_MOUSE_LL, skips if refused.
gamehq_add_test(tst_mousehooklazy
    tst_mousehooklazy.cpp
    "${CMAKE_SOURCE_DIR}/src/input/MouseHookDevice.cpp")
target_link_libraries(tst_mousehooklazy PRIVATE user32)

# cpo-o06e: the bounded neutral-state handoff, with no desktop session and no
# device: the one definition of "neutral", the held-control tracker and the
# runner's order (wait while the pad is held, release exactly once afterwards).
gamehq_add_test(tst_neutralhandoff
    tst_neutralhandoff.cpp
    "${CMAKE_SOURCE_DIR}/src/gameinput/NeutralHandoff.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/NeutralHandoffRunner.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp")

# cpo-o06f: what GameHQ may claim about controller isolation. The rule that makes
# the difference is negative - an API call alone may never produce full native
# isolation - so it is pinned exhaustively rather than by one example.
gamehq_add_test(tst_isolationcapability
    tst_isolationcapability.cpp
    "${CMAKE_SOURCE_DIR}/src/gameinput/IsolationCapability.cpp")

# cpo-o06d: the external controller-input receiver (developer-only).
#
# It is a separate process on purpose: whether GameHQ's exclusive-foreground
# GameInput request stops ANOTHER app from receiving the pad cannot be answered
# from inside GameHQ's process. It observes only (GameInput, XInput and a Raw
# Input background sink) — no injection, no hooks, no drivers, no virtual
# devices — and it is deliberately not part of any packaging payload: it is
# defined here, inside the GAMEHQ_BUILD_TESTS block, so a release build never
# contains it. Kept console-subsystem and statically linked, so an operator can
# copy the exe anywhere and run it without deploying Qt.
add_executable(gamehq_input_receiver
    "${CMAKE_SOURCE_DIR}/tools/input-receiver/GameHQInputReceiver.cpp"
    "${CMAKE_SOURCE_DIR}/tools/input-receiver/ReceiverModel.cpp"
    "${CMAKE_SOURCE_DIR}/tools/input-receiver/ReceiverProviders.cpp"
    "${CMAKE_SOURCE_DIR}/tools/input-receiver/ReceiverModel.h"
    "${CMAKE_SOURCE_DIR}/tools/input-receiver/ReceiverProviders.h")
target_include_directories(gamehq_input_receiver PRIVATE
    "${CMAKE_SOURCE_DIR}/tools/input-receiver"
    "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")
# The vendored GameInput.h needs the Unicode macros (see third_party/gameinput/README.md).
target_compile_definitions(gamehq_input_receiver PRIVATE UNICODE _UNICODE)
target_link_libraries(gamehq_input_receiver PRIVATE user32 gdi32)
target_link_options(gamehq_input_receiver PRIVATE -static)
set_target_properties(gamehq_input_receiver PROPERTIES WIN32_EXECUTABLE FALSE)
gamehq_enable_warnings(gamehq_input_receiver)

# The receiver's own tests, plus the experiment that measures the exclusive
# policy from outside: the pure log/phase/verdict logic, the receiver as a
# process (startup, REFUSED arguments, no-controller handling, bounded exit) and
# one live run driven by the SHIPPED policy path — GameInputFocusController
# asking ProductionGameInputApi, exactly as cpo-o06c wired it up in the app.
#
# The live case prints the measured verdict per provider and asserts only the
# mechanics: the phases happened, the receiver stayed a background process, and
# every provider produced a verdict. "The other client kept receiving the pad"
# is a measurement, not a harness failure, and a run whose baseline saw nothing
# reports not-measurable instead of claiming isolation.
gamehq_add_test(tst_inputreceiver
    tst_inputreceiver.cpp
    "${CMAKE_SOURCE_DIR}/tools/input-receiver/ReceiverModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/ProductionGameInputApi.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputFocusController.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/ForegroundApi.cpp")
target_include_directories(tst_inputreceiver PRIVATE
    "${CMAKE_SOURCE_DIR}/tools/input-receiver"
    "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")
target_compile_definitions(tst_inputreceiver PRIVATE
    GAMEHQ_INPUT_RECEIVER="$<TARGET_FILE:gamehq_input_receiver>")
target_link_libraries(tst_inputreceiver PRIVATE Qt6::Gui user32)
add_dependencies(tst_inputreceiver gamehq_input_receiver)
# The live case spends about fifteen seconds in real phases on top of three
# window/focus transitions; two minutes is the honest budget for it.
set_tests_properties(tst_inputreceiver PROPERTIES TIMEOUT 300)

# Compile the exact production policy under both channel defaults.
foreach(hid_default IN ITEMS 0 1)
    gamehq_add_test(tst_sonyhidpolicy_${hid_default} tst_sonyhidpolicy.cpp)
    target_compile_definitions(tst_sonyhidpolicy_${hid_default} PRIVATE
        GAMEHQ_SONY_HID_READER_DEFAULT=${hid_default}
        GAMEHQ_EXPECTED_HID_DEFAULT=${hid_default})
endforeach()
