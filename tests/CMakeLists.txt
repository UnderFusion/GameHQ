# First automated test target (0.5.71) — pure logic only: no database, no GUI,
# no game process. See docs/dev-setup.md for the run command.
#
# Tests link narrow shared targets when available. Other fixtures compile only
# the sources they exercise and declare their platform dependencies explicitly.
find_package(Qt6 REQUIRED COMPONENTS Test)
find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)

set(GAMEHQ_QT_TEST_REPORT_DIR "${CMAKE_BINARY_DIR}/Testing/GameHQ-Qt")
file(MAKE_DIRECTORY "${GAMEHQ_QT_TEST_REPORT_DIR}")

function(gamehq_add_test name)
    add_executable(${name} ${ARGN})
    target_include_directories(${name} PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
        "${CMAKE_BINARY_DIR}/generated")
    target_link_libraries(${name} PRIVATE Qt6::Test)
    # Console subsystem, explicitly: the app sets WIN32_EXECUTABLE project-wide,
    # and a GUI-subsystem test exe still passes but writes its results to a
    # console it does not have — ctest then reports a pass with no output.
    set_target_properties(${name} PROPERTIES WIN32_EXECUTABLE FALSE)
    add_test(NAME ${name} COMMAND ${name}
        -o -,txt -o "${GAMEHQ_QT_TEST_REPORT_DIR}/${name}.xml,junitxml")
    # The test exes are not deployed with windeployqt, so a plain `ctest` run
    # cannot resolve Qt6Core.dll and Windows answers with one modal "DLL was
    # not found" box per test — ctest then hangs until every box is dismissed.
    # Handing each test the project-local Qt bin directory keeps `ctest` a
    # non-interactive command.
    # Every test is bounded. Without this, one hung test consumes the whole CI
    # job budget and reports nothing useful; the slowest test here finishes in
    # about seven seconds, so two minutes is generous while still failing fast.
    # Tests that legitimately need longer raise it explicitly below.
    set_tests_properties(${name} PROPERTIES
        TIMEOUT 120
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endfunction()

# Execute recent sidebar navigation and layout guards from production QML.
gamehq_add_test(tst_recentui tst_recentui.cpp)
target_link_libraries(tst_recentui PRIVATE Qt6::Qml)
target_compile_definitions(tst_recentui PRIVATE GAMEHQ_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

# Main-window controller routing with the real delete confirmation and focus.
gamehq_add_test(tst_maindeleteui tst_maindeleteui.cpp)
target_link_libraries(tst_maindeleteui PRIVATE Qt6::Quick Qt6::Qml)
target_compile_definitions(tst_maindeleteui PRIVATE GAMEHQ_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
set_tests_properties(tst_maindeleteui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")

gamehq_add_test(tst_aboutbetatoggle tst_aboutbetatoggle.cpp
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp")
target_link_libraries(tst_aboutbetatoggle PRIVATE Qt6::Quick Qt6::Qml)
target_compile_definitions(tst_aboutbetatoggle PRIVATE GAMEHQ_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
set_tests_properties(tst_aboutbetatoggle PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
gamehq_add_id_translations(tst_aboutbetatoggle
    TS_FILES "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_en_US.ts"
    LUPDATE_OPTIONS -no-obsolete)

# Include the existing QML layout suites in the complete CTest run.
find_program(GAMEHQ_QMLTESTRUNNER NAMES qmltestrunner HINTS "${CMAKE_PREFIX_PATH}/bin" REQUIRED)
foreach(suite IN ITEMS interfacescaling overlaylayout overlaypanels)
    add_test(NAME tst_${suite}
        COMMAND "${GAMEHQ_QMLTESTRUNNER}" -input "${CMAKE_SOURCE_DIR}/tests/qml/tst_${suite}.qml"
                -import "${CMAKE_SOURCE_DIR}/tests/qml/imports" -platform offscreen
                -o -,txt -o "${GAMEHQ_QT_TEST_REPORT_DIR}/tst_${suite}.xml,junitxml")
    set_tests_properties(tst_${suite} PROPERTIES TIMEOUT 120)
endforeach()
set_tests_properties(tst_overlaypanels PROPERTIES ENVIRONMENT "QT_QUICK_BACKEND=software")

gamehq_add_test(tst_mediasessionprototype
    tst_mediasessionprototype.cpp
    "${CMAKE_SOURCE_DIR}/spike/media-session/MediaSessionPrototype.h"
    "${CMAKE_SOURCE_DIR}/spike/media-session/MediaSessionPrototype.cpp")
target_include_directories(tst_mediasessionprototype PRIVATE
    "${CMAKE_SOURCE_DIR}/spike/media-session")

# The Windows broker probe is opt-in and never runs with CTest or GameHQ.
add_executable(media_session_broker_probe EXCLUDE_FROM_ALL
    "${CMAKE_SOURCE_DIR}/spike/media-session/WindowsBrokerProbe.cpp")
set_target_properties(media_session_broker_probe PROPERTIES WIN32_EXECUTABLE FALSE)
target_link_libraries(media_session_broker_probe PRIVATE runtimeobject uuid)

gamehq_add_test(tst_gameidentity tst_gameidentity.cpp)

# p7-1: every built-in key is explicitly live or restart-required. The policy
# stays pure; group tests prove mixed replay resets request one rebuild only.
gamehq_add_test(tst_settingsapplypolicy
    tst_settingsapplypolicy.cpp
    "${CMAKE_SOURCE_DIR}/src/config/SettingsApplyPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp")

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
    "${CMAKE_SOURCE_DIR}/src/input/PerfTrace.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp")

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
    "${CMAKE_SOURCE_DIR}/src/input/ControllerIdentity.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp")
target_link_libraries(tst_providercontrolmap PRIVATE user32 cfgmgr32 hid winmm)

# Pure policy test: no database, no Qt GUI. Covers the frozen decision order in
# BindingRelation that both the editor and the runtime depend on.
gamehq_add_test(tst_bindingrelation
    tst_bindingrelation.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingRelation.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp")
# BindingResolver.h (reached through BindingRelation) includes
# storage/CaptureDatabase.h, whose <QSqlDatabase> include needs Qt::Sql on the
# include path. The tested code never opens a database (same precedent as
# tst_gamerowrepair).
target_link_libraries(tst_bindingrelation PRIVATE Qt6::Sql)

# Steam Input conflict help (guidance only): manifest AppID lookup, which
# advised buttons drive a Global shortcut, and the per-game reviewed state.
gamehq_add_test(tst_steaminputadvice
    tst_steaminputadvice.cpp
    "${CMAKE_SOURCE_DIR}/src/games/SteamAppLookup.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/SteamInputAdvice.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp")
target_link_libraries(tst_steaminputadvice PRIVATE Qt6::Sql)

# aud3-b3: the Settings > Input > Steam Input helper through injected providers
# and a fake Steam library in a temp folder: no Steam, no URL opened, no toast.
gamehq_add_test(tst_steaminputhelper
    tst_steaminputhelper.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/SteamInputHelper.cpp"
    "${CMAKE_SOURCE_DIR}/src/games/SteamAppLookup.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/SteamInputAdvice.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp")
target_link_libraries(tst_steaminputhelper PRIVATE Qt6::Sql)

# Autostart ownership: a copy only removes the shared Run value it owns.
gamehq_add_test(tst_startupmanager
    tst_startupmanager.cpp
    "${CMAKE_SOURCE_DIR}/src/app/StartupManager.cpp")

# Pure model test: the trigger/gesture specs, their canonical serialization and
# the validation that guards the parse boundary. No database, no device.
gamehq_add_test(tst_bindingpattern
    tst_bindingpattern.cpp
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp")

# The recognizer's timing state machine, driven through a fake facts provider:
# no database, no device, no binding table.
gamehq_add_test(tst_inputpattern
    tst_inputpattern.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputPatternRecognizer.cpp")

# Clamping and the one-release migration behind the gesture timing settings.
gamehq_add_test(tst_gesturetiming
    tst_gesturetiming.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/GestureTiming.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputPatternRecognizer.cpp")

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
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputRouter.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/GameInputRouter.h"
    "${CMAKE_SOURCE_DIR}/src/input/PhysicalControllerRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/CapabilityEventRouter.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ProviderIntegration.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_gameinputrouter PRIVATE Qt6::Sql Qt6::Gui Qt6::Widgets)

gamehq_add_test(tst_gamepadcontrols
    tst_gamepadcontrols.cpp
    "${CMAKE_SOURCE_DIR}/src/input/Gamepad.h"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp")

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
    "${CMAKE_SOURCE_DIR}/src/input/PhysicalControllerRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp")

# t25 cross-provider integration: shared registry + capability router across
# Sony Raw / GameInput / XInput / WinMM / Raw HID, exactly-one-edge dedup,
# identity upgrade, and the complete v3 standard-control map.
gamehq_add_test(tst_providerintegration
    tst_providerintegration.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ProviderIntegration.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/CapabilityEventRouter.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/PhysicalControllerRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp")
target_include_directories(tst_providerintegration PRIVATE
    "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")

gamehq_add_test(tst_controlleracceptance
    tst_controlleracceptance.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingRuntime.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingRelation.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputPatternRecognizer.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ProviderIntegration.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/CapabilityEventRouter.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/PhysicalControllerRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_controlleracceptance PRIVATE Qt6::Sql Qt6::Gui Qt6::Widgets)

target_include_directories(tst_gameinputrouter PRIVATE
    "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")

gamehq_add_test(tst_selectiverawhid
    tst_selectiverawhid.cpp
    "${CMAKE_SOURCE_DIR}/src/input/SelectiveRawHidFallback.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp")

# Pure logic: bounded rings, probe window, privacy redaction, export layout.
gamehq_add_test(tst_inputdiagnostics
    tst_inputdiagnostics.cpp
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp")

# cpo-o06a: the overlay's focus/controller record. Pure formatting and derived
# verdicts, so the one thing that matters — that an in-process record can never
# claim controller isolation it did not measure — is pinned without a desktop
# session, a game or a controller.
gamehq_add_test(tst_overlayfocustrace
    tst_overlayfocustrace.cpp
    "${CMAKE_SOURCE_DIR}/src/gameinput/NeutralHandoff.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/IsolationCapability.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/OverlayFocusTrace.cpp")

# Verify + bounded-retry policy behind the overlay's foreground grab, driven
# through a fake ForegroundApi that can refuse deterministically.
gamehq_add_test(tst_foregroundacquirer
    tst_foregroundacquirer.cpp
    "${CMAKE_SOURCE_DIR}/src/overlay/ForegroundAcquirer.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/ForegroundApi.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp")
target_link_libraries(tst_foregroundacquirer PRIVATE user32)

# cpo-o02: the single non-activating overlay presentation path. The fake seam
# proves the flag/ordering contract (including an HWND swap no machine
# reproduces on demand); the last case drives the production QWindow adapter
# against real Windows and skips only on a session that cannot hold focus.
gamehq_add_test(tst_overlaypresenter
    tst_overlaypresenter.cpp
    "${CMAKE_SOURCE_DIR}/src/overlay/OverlayPresenter.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/ForegroundApi.cpp")
target_link_libraries(tst_overlaypresenter PRIVATE Qt6::Gui user32)

# cpo-o03: the overlay's lifetime/focus rules are pure — every Win32 query the
# manager performs is expressed as a fact, so the decisions (keep, rebind to a
# replaced game window, hide) are testable without a game, a desktop session or
# a QML window. The last case audits that the overlay's popups are still
# in-window items rather than separate native windows.
gamehq_add_test(tst_overlaylifetime
    tst_overlaylifetime.cpp
    "${CMAKE_SOURCE_DIR}/src/overlay/OverlayLifetimePolicy.cpp")
target_compile_definitions(tst_overlaylifetime PRIVATE
    GAMEHQ_SOURCE_DIR="${CMAKE_SOURCE_DIR}/src")

# cpo-o04: the overlay's input contract — what GameHQ fires while the overlay
# is visible, the escape routes, and the audit that no shipped trigger+gesture
# delivers two actions. Drives the same arbitration the runtime uses
# (OverlayInput::select, which BindingResolver::matching delegates to) against
# the shipped default table: no database, no Win32, no device.
gamehq_add_test(tst_overlayinput
    tst_overlayinput.cpp
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp")
# DefaultBindings.h reaches BindingResolver.h -> storage/CaptureDatabase.h; the
# <QSqlDatabase> include needs Qt::Sql on the include path even though no test
# here touches a database (same precedent as tst_gamerowrepair).
target_link_libraries(tst_overlayinput PRIVATE Qt6::Sql)

# The shell contract lives in the real QML, so this suite reads it
# from the source tree (left/right is seek-only; L1/R1 switches).
target_compile_definitions(tst_overlayinput PRIVATE
    GAMEHQ_SOURCE_DIR="${CMAKE_SOURCE_DIR}/src")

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
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControllerIdentity.cpp")
target_link_libraries(tst_rawinputflood PRIVATE user32 cfgmgr32 hid)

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

# Owning-engine teardown, with real mouse parsing/hook lifecycle and isolated DB.
gamehq_add_test(tst_inputengineshutdown
    tst_inputengineshutdown.cpp
    "${CMAKE_SOURCE_DIR}/src/input/Gamepad.h")
foreach(unit IN ITEMS
    InputEngine InputEngine_Arbitration InputEngine_HidHide InputEngine_Mapping
    InputEngine_Wiring InputEngine_Providers InputEngine_Actions
    InputEngine_KeyboardMouse InputEngine_Diagnostics NavRepeater
    MouseHookDevice BindingRuntime BindingEditorModel BindingResolver
    BindingEditorModel_Persistence BindingEditorModel_AssignmentEditor
    MappingPresetMaterializer MappingAssignmentResolver MappingPresetModel
    BindingPattern BindingRelation ContextOverrideCatalog InputPatternRecognizer
    ActionCatalog ControlId ControllerIdentity GestureTiming HotkeyManager
    DualSenseDevice DualSenseDevice_RawInputWindow DualSenseDevice_SourceArbitration
    DualSenseDevice_ReportDecoding SonyHidReader SonyReportQueue XInputDevice WinMMDevice RawInputApi HidCloakMonitor
    SelectiveRawHidFallback RawHidBindingCatalog ProviderIntegration
    PhysicalControllerRegistry CapabilityEventRouter ExtraButtonCatalog
    InputDiagnostics InputRateMonitor PerfTrace EventLoopStallMonitor
    DefaultBindings OverlayInputPolicy SteamInputAdvice)
    target_sources(tst_inputengineshutdown PRIVATE "${CMAKE_SOURCE_DIR}/src/input/${unit}.cpp")
endforeach()
foreach(unit IN ITEMS GameInputRouter ProductionGameInputApi GameInputWrapper
    GameInputFocusController
    GameInputEventQueue GameInputQtDispatcher)
    target_sources(tst_inputengineshutdown PRIVATE "${CMAKE_SOURCE_DIR}/src/gameinput/${unit}.cpp")
endforeach()
target_sources(tst_inputengineshutdown PRIVATE
    "${CMAKE_SOURCE_DIR}/src/capture/CaptureRequest.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp")
target_include_directories(tst_inputengineshutdown PRIVATE
    "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")
target_link_libraries(tst_inputengineshutdown PRIVATE
    Qt6::Sql Qt6::Gui Qt6::Widgets user32 winmm cfgmgr32 hid)

gamehq_add_test(tst_configmanager
    tst_configmanager.cpp
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp")

gamehq_add_test(tst_navigationstate
    tst_navigationstate.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/NavigationState.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp")

gamehq_add_test(tst_windowplacement
    tst_windowplacement.cpp
    "${CMAKE_SOURCE_DIR}/src/core/WindowPlacement.cpp")

gamehq_add_test(tst_gamepins
    tst_gamepins.cpp
    "${CMAKE_SOURCE_DIR}/src/core/GamePins.cpp")

gamehq_add_test(tst_portableprofileimporter
    tst_portableprofileimporter.cpp
    "${CMAKE_SOURCE_DIR}/src/config/PortableProfileImporter.cpp")
target_link_libraries(tst_portableprofileimporter PRIVATE Qt6::Sql gamehq_release_trust)

gamehq_add_test(tst_gamerowrepair
    tst_gamerowrepair.cpp
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp")
# GameRowRepair.cpp's other half (normalizeDuplicateNames) talks to QSqlDatabase,
# so the translation unit needs Qt::Sql to link even though the tested function
# does not touch it.
target_link_libraries(tst_gamerowrepair PRIVATE Qt6::Sql)

gamehq_add_test(tst_versionnumber
    tst_versionnumber.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/VersionNumber.cpp")

gamehq_add_test(tst_remotereleasenotes
    tst_remotereleasenotes.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/RemoteReleaseNotes.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/ReleaseCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/VersionNumber.cpp"
    "${CMAKE_SOURCE_DIR}/src/app/ReleaseNotes.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp")
target_link_libraries(tst_remotereleasenotes PRIVATE Qt6::Network)

gamehq_add_test(tst_releasenotes
    tst_releasenotes.cpp
    "${CMAKE_SOURCE_DIR}/src/app/ReleaseNotes.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp")
target_compile_definitions(tst_releasenotes PRIVATE
    GAMEHQ_RELEASE_NOTES_GENERATED_DIR="${CMAKE_SOURCE_DIR}/assets/release-notes/generated"
    GAMEHQ_RELEASE_NOTES_SOURCE_DIR="${CMAKE_SOURCE_DIR}/assets/release-notes"
    GAMEHQ_LOCALE_MANIFEST_FILE="${CMAKE_SOURCE_DIR}/i18n/locales.json")

gamehq_add_test(tst_releasetrust tst_releasetrust.cpp)
target_link_libraries(tst_releasetrust PRIVATE gamehq_release_trust)
target_compile_definitions(tst_releasetrust PRIVATE
    UPDATER_EXE="$<TARGET_FILE:GameHQUpdater>"
    GAMEHQ_RELEASE_VECTOR="${CMAKE_SOURCE_DIR}/tests/fixtures/release-trust/gamehq-test-vector.json")
add_dependencies(tst_releasetrust GameHQUpdater)

# TEST ONLY signing helper. Kept out of gamehq_release_trust so no shipped
# binary can ever produce a release signature. It pulls in the TEST-ONLY trust
# variant (src/CMakeLists.txt), which is what lets a shipping-configured build
# still verify these synthetic signatures: the trusted RFC vector key is linked
# into the test executable, never into GameHQ.exe or GameHQUpdater.exe.
add_library(gamehq_test_release_signer STATIC support/TestReleaseSigner.cpp)
target_include_directories(gamehq_test_release_signer
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/support"
    PRIVATE "${monocypher_SOURCE_DIR}/src" "${monocypher_SOURCE_DIR}/src/optional")
target_link_libraries(gamehq_test_release_signer PUBLIC gamehq_release_trust_testkeys)

gamehq_add_test(tst_releasemanifest tst_releasemanifest.cpp)
target_link_libraries(tst_releasemanifest PRIVATE gamehq_release_trust_testkeys)
target_compile_definitions(tst_releasemanifest PRIVATE
    GAMEHQ_RELEASE_VECTOR="${CMAKE_SOURCE_DIR}/tests/fixtures/release-trust/gamehq-test-vector.json")

gamehq_add_test(tst_updatemaintenance
    tst_updatemaintenance.cpp
    "${CMAKE_SOURCE_DIR}/src/core/UpdateMaintenance.cpp")

gamehq_add_test(tst_applicationmutex
    tst_applicationmutex.cpp
    "${CMAKE_SOURCE_DIR}/src/core/ApplicationMutex.cpp")

gamehq_add_test(tst_integrationprotocol
    tst_integrationprotocol.cpp
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalPeer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.h")
target_link_libraries(tst_integrationprotocol PRIVATE Qt6::Network)

gamehq_add_test(tst_integrationservice
    tst_integrationservice.cpp
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalPeer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.h"
    "${CMAKE_SOURCE_DIR}/src/integration/ExternalGameContext.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/ExternalGameContext.h"
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationService.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationService.h")
target_link_libraries(tst_integrationservice PRIVATE Qt6::Network)

# t42/A12: both local IPC endpoints under bursts, stalls and malformed input.
gamehq_add_test(tst_ipcbounds
    tst_ipcbounds.cpp
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalPeer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.h")
target_link_libraries(tst_ipcbounds PRIVATE Qt6::Network psapi)

add_executable(integration_server_fixture
    integration_server_fixture.cpp
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalPeer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalIntegrationServer.h"
    "${CMAKE_SOURCE_DIR}/src/integration/ExternalGameContext.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/ExternalGameContext.h"
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationService.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationService.h")
target_include_directories(integration_server_fixture PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(integration_server_fixture PRIVATE Qt6::Core Qt6::Network)
set_target_properties(integration_server_fixture PROPERTIES WIN32_EXECUTABLE FALSE)

gamehq_add_test(tst_integrationclient
    tst_integrationclient.cpp
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/IntegrationClient.cpp")
target_link_libraries(tst_integrationclient PRIVATE Qt6::Network)
target_compile_definitions(tst_integrationclient PRIVATE
    INTEGRATION_SERVER_FIXTURE="$<TARGET_FILE:integration_server_fixture>")
add_dependencies(tst_integrationclient integration_server_fixture)

gamehq_add_test(tst_gamemetadatabackfill
    tst_gamemetadatabackfill.cpp
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_gamemetadatabackfill PRIVATE Qt6::Sql Qt6::Gui Qt6::Widgets)

gamehq_add_test(tst_gameiconcache
    tst_gameiconcache.cpp
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_gameiconcache PRIVATE Qt6::Gui Qt6::Widgets)
# Shell icons come from the Windows platform theme; the offscreen platform a
# release run exports only has generic icons. No window is ever created.
set_tests_properties(tst_gameiconcache PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows")

gamehq_add_test(tst_captureiconrefresh
    tst_captureiconrefresh.cpp
    # CaptureDatabase validates preset rows through the shared binding grammar.
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_captureiconrefresh PRIVATE Qt6::Sql Qt6::Gui Qt6::Widgets)

# Capture deletion: file/DB failure paths with an injected filesystem seam.
gamehq_add_test(tst_capturelibrarydeletion
    tst_capturelibrarydeletion.cpp
    # CaptureDatabase validates preset rows through the shared binding grammar.
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/CaptureLibraryService.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.h"
    "${CMAKE_SOURCE_DIR}/src/ui/GalleryModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/ShellActions.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayExporter.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/Fmp4Index.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
# ThumbnailService pulls ReplayExporter in for video thumbnails, which needs
# the Media Foundation import libraries even though no test decodes a clip.
target_link_libraries(tst_capturelibrarydeletion PRIVATE
    Qt6::Sql Qt6::Gui Qt6::Widgets ole32 mfplat mfreadwrite mfuuid mf)

# Capture commit: what the library actually did with a finished capture.
gamehq_add_test(tst_capturecommitoutcome
    tst_capturecommitoutcome.cpp
    # CaptureDatabase validates preset rows through the shared binding grammar.
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/CaptureLibraryService.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.h"
    "${CMAKE_SOURCE_DIR}/src/ui/GalleryModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/ShellActions.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayExporter.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/Fmp4Index.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_capturecommitoutcome PRIVATE
    Qt6::Sql Qt6::Gui Qt6::Widgets ole32 mfplat mfreadwrite mfuuid mf)

# t38/A08: bounded, deduplicated thumbnail jobs; commit before preview.
gamehq_add_test(tst_thumbnailscheduler
    tst_thumbnailscheduler.cpp
    # CaptureDatabase validates preset rows through the shared binding grammar.
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/CaptureLibraryService.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.h"
    "${CMAKE_SOURCE_DIR}/src/ui/GalleryModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/ShellActions.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayExporter.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/Fmp4Index.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_thumbnailscheduler PRIVATE
    Qt6::Sql Qt6::Gui Qt6::Widgets ole32 mfplat mfreadwrite mfuuid mf)

# t39/A09: library models and queries at 1k/10k/50k rows.
gamehq_add_test(tst_galleryscale
    tst_galleryscale.cpp
    # CaptureDatabase validates preset rows through the shared binding grammar.
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/CaptureLibraryService.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.h"
    "${CMAKE_SOURCE_DIR}/src/ui/GalleryModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/ShellActions.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayExporter.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/Fmp4Index.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_galleryscale PRIVATE
    Qt6::Sql Qt6::Gui Qt6::Widgets ole32 psapi mfplat mfreadwrite mfuuid mf)

# Library follows the disk: vanished media hidden (never deleted), restored media back.
gamehq_add_test(tst_capturefilesync
    tst_capturefilesync.cpp
    # CaptureDatabase validates preset rows through the shared binding grammar.
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/GalleryModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureScanner.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureFolderWatcher.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayExporter.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/Fmp4Index.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_capturefilesync PRIVATE
    Qt6::Sql Qt6::Gui Qt6::Widgets ole32 mfplat mfreadwrite mfuuid mf)

# aud3-b3: how a pass finds new captures - roots and their order, media
# suffixes, game/source inference, nested roots, tombstones. Managed roots are
# stubbed in the test (CaptureLocations.h is listed for its moc only), so no
# real capture folder is ever walked.
gamehq_add_test(tst_capturescanner
    tst_capturescanner.cpp
    "${CMAKE_SOURCE_DIR}/src/config/CaptureLocations.h"
    # CaptureDatabase validates preset rows through the shared binding grammar.
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureScanner.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayExporter.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/Fmp4Index.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_capturescanner PRIVATE
    Qt6::Sql Qt6::Gui Qt6::Widgets ole32 mfplat mfreadwrite mfuuid mf)
# Portable, like tst_replaythumbnail: Paths::dataDir() (reached through
# repairMovedPath for a watched folder that does not exist) then stays next to
# the test exe instead of adopting legacy folders in the user profile.
set_target_properties(tst_capturescanner PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/capturescanner")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/tests/capturescanner/portable.flag" CONTENT "")

# aud3-b3: SettingsRouter's outcomes for the capture-root keys through the real
# CaptureLocations, in temporary folders. Portable for the same reason as above;
# the startup key is not driven (it writes the user's Run key).
gamehq_add_test(tst_settingsrouter
    tst_settingsrouter.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/SettingsRouter.cpp"
    "${CMAKE_SOURCE_DIR}/src/app/StartupManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/CaptureLocations.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_settingsrouter PRIVATE gamehq_game_identity)
set_target_properties(tst_settingsrouter PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/settingsrouter")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/tests/settingsrouter/portable.flag" CONTENT "")

gamehq_add_test(tst_capturedatabaserepair
    tst_capturedatabaserepair.cpp
    # CaptureDatabase validates preset rows through the shared binding grammar.
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_capturedatabaserepair PRIVATE Qt6::Sql Qt6::Gui Qt6::Widgets)

gamehq_add_test(tst_bindingeditor
    tst_bindingeditor.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputPatternRecognizer.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingEditorModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingEditorModel_Persistence.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingEditorModel_AssignmentEditor.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingRelation.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingRuntime.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControllerIdentity.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/RawHidBindingCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/SelectiveRawHidFallback.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_bindingeditor PRIVATE Qt6::Sql Qt6::Gui Qt6::Widgets)
gamehq_add_id_translations(tst_bindingeditor
    TS_FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_en_US.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_pl_PL.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_zh_Hans.ts"
    LUPDATE_OPTIONS -no-obsolete
)

# Catalog/default-binding invariants: unique ids, no duplicate default slots,
# every default resolves to a real action and parses as a valid pattern.
# BindingResolver::defaultBindings() is static, but its translation unit talks
# to the database, hence the storage sources and Qt::Sql below.
gamehq_add_test(tst_actioncatalog
    tst_actioncatalog.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_actioncatalog PRIVATE Qt6::Sql Qt6::Gui Qt6::Widgets)

# Schema v3 -> v4 compatibility: every stored activation keeps its meaning.
gamehq_add_test(tst_bindingmigration
    tst_bindingmigration.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_bindingmigration PRIVATE Qt6::Sql Qt6::Gui Qt6::Widgets)

# Mapping-preset storage (schema v8): transactional CRUD, typed targets and the
# rollback guarantees a later migration has to trust (docs/mapping-presets.md).
gamehq_add_test(tst_mappingpresetstorage
    tst_mappingpresetstorage.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_mappingpresetstorage PRIVATE Qt6::Sql Qt6::Gui Qt6::Widgets)

# Mapping-preset model (cpo-p06): the library/assignment facade, the reserved
# Built-in artifact, provenance-derived targets, adopt-and-mask and the
# runtime-refresh boundaries the Settings screen depends on.
gamehq_add_test(tst_mappingpresetmodel
    tst_mappingpresetmodel.cpp
    "${CMAKE_SOURCE_DIR}/src/input/MappingPresetModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/MappingAssignmentResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_mappingpresetmodel PRIVATE Qt6::Sql Qt6::Gui Qt6::Widgets)

# The real MappingPresetSection.qml driven by the real model: the cpo-p06
# acceptance review found the assignment picker dead in QML (the option list was
# returned instead of assigned to the bound property), which no C++ suite can
# see. This one loads the shipped QML file and inspects the controls.
gamehq_add_test(tst_mappingpresetsection
    tst_mappingpresetsection.cpp
    "${CMAKE_SOURCE_DIR}/src/input/MappingPresetModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/MappingAssignmentResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_mappingpresetsection PRIVATE Qt6::Sql Qt6::Gui Qt6::Widgets Qt6::Qml Qt6::Quick)
# The QML file is read from the source tree; the GameHQ module (Theme, the
# settings row/button/combobox components it imports) comes from the build tree,
# so the app target is built first and its module directory is the import path.
target_compile_definitions(tst_mappingpresetsection PRIVATE
    GAMEHQ_QML_SOURCE_DIR="${CMAKE_SOURCE_DIR}/src"
    GAMEHQ_QML_IMPORT_DIR="${CMAKE_BINARY_DIR}/src")
add_dependencies(tst_mappingpresetsection GameHQ)

# Runtime materialization of the mapping migration (cpo-p03): the bounded
# compatibility phase that folds a live alias chain, proves the persisted
# content equal to legacy resolution and only then promotes the chain.
gamehq_add_test(tst_presetmaterializer
    tst_presetmaterializer.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/MappingPresetMaterializer.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_presetmaterializer PRIVATE Qt6::Sql Qt6::Gui Qt6::Widgets)

# Assignment resolution (cpo-p04): the winner rule game -> controller ->
# group_default -> builtin, with the source named and broken assignments
# stepping down the chain (docs/mapping-presets.md sections 4 and 7).
gamehq_add_test(tst_mappingassignmentresolver
    tst_mappingassignmentresolver.cpp
    "${CMAKE_SOURCE_DIR}/src/input/MappingAssignmentResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingPattern.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControlId.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Migrations.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_Bindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureDatabase_MappingPresets.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureQueries.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameRowRepair.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameMetadataBackfill.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/GameIconCache.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")
target_link_libraries(tst_mappingassignmentresolver PRIVATE Qt6::Sql Qt6::Gui Qt6::Widgets)

# Stand-in for app\GameHQ.exe: it reports the arguments Windows actually handed
# it, so the launcher's pass-through can be checked against a real process.
gamehq_add_test(tst_updateschedule
    tst_updateschedule.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/UpdateSchedule.cpp")

# Discovery end to end: a local HTTP fixture stands in for GitHub, and the test
# asserts the UpdateService state the banner and About bind to.
gamehq_add_test(tst_updatediscovery
    tst_updatediscovery.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/UpdateService.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/GitHubReleaseSource.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/ReleaseCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/VersionNumber.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/RemoteReleaseNotes.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/UpdateDownloader.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/UpdatePreflight.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/UpdateSchedule.cpp"
    "${CMAKE_SOURCE_DIR}/src/app/ReleaseNotes.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp")
target_link_libraries(tst_updatediscovery PRIVATE Qt6::Network Qt6::Gui gamehq_test_release_signer)
target_compile_definitions(tst_updatediscovery PRIVATE GAMEHQ_UPDATE_SERVICE_TEST_HOOKS
    GAMEHQ_PUBLIC_RELEASES_TEST_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/public-releases-stable.json")

gamehq_add_test(tst_releasecatalog
    tst_releasecatalog.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/ReleaseCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/VersionNumber.cpp")

gamehq_add_test(tst_logrotation
    tst_logrotation.cpp
    "${CMAKE_SOURCE_DIR}/src/diagnostics/Logger.cpp")

# t43/A13: caller-side cost of logging, concurrency and byte-accurate rotation.
gamehq_add_test(tst_logperf
    tst_logperf.cpp
    "${CMAKE_SOURCE_DIR}/src/diagnostics/Logger.cpp")

# Crash-dump naming and retention (pure helpers; nothing crashes here).
# Child process that installs CrashDump and then really crashes.
add_executable(crashdump_fixture crashdump_fixture.cpp
    "${CMAKE_SOURCE_DIR}/src/diagnostics/CrashDump.cpp")
target_include_directories(crashdump_fixture PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(crashdump_fixture PRIVATE Qt6::Core)
set_target_properties(crashdump_fixture PROPERTIES WIN32_EXECUTABLE FALSE)

gamehq_add_test(tst_crashdump
    tst_crashdump.cpp
    "${CMAKE_SOURCE_DIR}/src/diagnostics/CrashDump.cpp")
target_compile_definitions(tst_crashdump PRIVATE
    CRASHDUMP_FIXTURE="$<TARGET_FILE:crashdump_fixture>")
add_dependencies(tst_crashdump crashdump_fixture)

add_executable(process_identity_fixture process_identity_fixture.cpp)
target_link_options(process_identity_fixture PRIVATE -static -municode)
set_target_properties(process_identity_fixture PROPERTIES WIN32_EXECUTABLE FALSE)

# aud3-f14: adopting the library database from its former names never strands
# it behind an empty new file when the rename fails.
gamehq_add_test(tst_legacymigration
    tst_legacymigration.cpp
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")

gamehq_add_test(tst_processidentity
    tst_processidentity.cpp
    "${CMAKE_SOURCE_DIR}/src/core/ProcessIdentity.cpp")
target_compile_definitions(tst_processidentity PRIVATE
    PROCESS_IDENTITY_FIXTURE="$<TARGET_FILE:process_identity_fixture>")
add_dependencies(tst_processidentity process_identity_fixture)

gamehq_add_test(tst_storedpaths
    tst_storedpaths.cpp
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp")

gamehq_add_test(tst_capturepublisher
    tst_capturepublisher.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/CapturePublisher.cpp")

# Recorder restore/trim and export-task lifetime with file fixtures, plus
# partial-segment encoding/remux with synthetic video and audio, plus bounded
# desktop and game-audio WASAPI initialization checks (no window or playback).
# aud3-f7: crafted fMP4 metadata and a stalled sample reader fail safely.
gamehq_add_test(tst_replayexporthardening
    tst_replayexporthardening.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayExporter.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/Fmp4Index.cpp")
target_link_libraries(tst_replayexporthardening PRIVATE
    Qt6::Gui ole32 mfplat mfreadwrite mfuuid mf)

gamehq_add_test(tst_segmentrecorder
    tst_segmentrecorder.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/AudioCapture.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/AudioSourcePolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayExporter.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/Fmp4Index.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentRecorder.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/HwH264Encoder.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentLease.cpp")
target_link_libraries(tst_segmentrecorder PRIVATE
    Qt6::Gui d3d11 dxguid ole32 oleaut32 mfplat mfreadwrite mfuuid uuid ksuser mmdevapi)
# Only generated media. The full suite also opens real audio endpoints.
add_test(NAME tst_segmentrecorder_synthetic COMMAND tst_segmentrecorder
    silentStretchKeepsAudioContinuousAndInSync captureGapKeepsTheVideoTimeline
    reusedEncoderWritesIndependentSegments exportRecoversSamplesMediaFoundationSkips
    -o -,txt -o "${GAMEHQ_QT_TEST_REPORT_DIR}/tst_segmentrecorder_synthetic.xml,junitxml")
set_tests_properties(tst_segmentrecorder_synthetic PROPERTIES
    TIMEOUT 120
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
# Separate tone-playing process for the opt-in game-audio test: process
# loopback must capture it on any output device and nothing else.
add_executable(audio_tone_fixture audio_tone_fixture.cpp)
target_link_options(audio_tone_fixture PRIVATE -static -municode)
target_link_libraries(audio_tone_fixture PRIVATE ole32 uuid ksuser)
set_target_properties(audio_tone_fixture PROPERTIES WIN32_EXECUTABLE FALSE)
target_compile_definitions(tst_segmentrecorder PRIVATE
    AUDIO_TONE_FIXTURE="$<TARGET_FILE:audio_tone_fixture>")
add_dependencies(tst_segmentrecorder audio_tone_fixture)

gamehq_add_test(tst_framepumpservice
    tst_framepumpservice.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/AudioSourcePolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayBufferState.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayBufferState.h")

# Capture-border verdict (p4-2): pure derivation, no WinRT and no capture device.
# Share Platform core (t9): provider contract, target/job/result rules.
gamehq_add_test(tst_sharecore
    tst_sharecore.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp")
target_link_libraries(tst_sharecore PRIVATE advapi32)

# Share Platform UI (t10): the real ShareDialog.qml driven by pad calls.
gamehq_add_test(tst_sharedialog
    tst_sharedialog.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp")
target_link_libraries(tst_sharedialog PRIVATE Qt6::Gui Qt6::Qml Qt6::Quick advapi32)
target_compile_definitions(tst_sharedialog PRIVATE
    GAMEHQ_QML_SOURCE_DIR="${CMAKE_SOURCE_DIR}/src"
    GAMEHQ_QML_IMPORT_DIR="${CMAKE_BINARY_DIR}/src")
add_dependencies(tst_sharedialog GameHQ)

# Share Platform security (t11): redaction, Credential Manager store, session dirs.
gamehq_add_test(tst_sharesecurity
    tst_sharesecurity.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareSecurity.cpp")
target_link_libraries(tst_sharesecurity PRIVATE advapi32)

# Telegram Desktop hand-off provider (t12): handler parsing, exact file, never "sent".
gamehq_add_test(tst_sharetelegramdesktop
    tst_sharetelegramdesktop.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/TelegramDesktopProvider.cpp")
target_link_libraries(tst_sharetelegramdesktop PRIVATE advapi32 shell32 user32)

# Discord Desktop hand-off provider (t14): clipboard + open, never "sent".
gamehq_add_test(tst_sharediscorddesktop
    tst_sharediscorddesktop.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordDesktopProvider.cpp")
target_link_libraries(tst_sharediscorddesktop PRIVATE advapi32 shell32 user32)

# Discord channel (webhook) provider (t17): multipart upload, sent only from the
# response, failure/rate-limit/revoked codes, secrets out of files and logs.
gamehq_add_test(tst_sharediscordwebhook
    tst_sharediscordwebhook.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordWebhookStore.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordWebhookUpload.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordWebhookProvider.cpp")
target_link_libraries(tst_sharediscordwebhook PRIVATE Qt6::Network advapi32)

# Share Provider API v1 (t18): handshake/version/capability negotiation, hostile
# input, target and job lifecycle, file-access boundary, disconnect and timeout.
gamehq_add_test(tst_shareexternalprovider
    tst_shareexternalprovider.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/external/ExternalProviderProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/external/ExternalProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalPeer.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/external/ExternalProviderHost.cpp")
target_link_libraries(tst_shareexternalprovider PRIVATE Qt6::Network advapi32)

# Share Provider API v1 conformance (t19): launches the sample provider as a
# separate process and talks to the real host over the real pipe. Skips itself
# when no Python 3 is installed (GAMEHQ_SHARE_PYTHON selects the interpreter).
gamehq_add_test(tst_shareexternalconformance
    tst_shareexternalconformance.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/external/ExternalProviderProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/external/ExternalProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalPeer.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/external/ExternalProviderHost.cpp")
target_link_libraries(tst_shareexternalconformance PRIVATE Qt6::Network advapi32)
target_compile_definitions(tst_shareexternalconformance PRIVATE
    GAMEHQ_SHARE_SAMPLE_PATH="${CMAKE_SOURCE_DIR}/integrations/share-provider/sample_provider.py")

gamehq_add_test(tst_captureborderstate
    tst_captureborderstate.cpp
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/CaptureBorderState.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/CaptureBorderState.h")

# p1-2: the identity that ties one capture press to its outcome in the log.
gamehq_add_test(tst_capturerequest
    tst_capturerequest.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/CaptureRequest.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/CaptureRequest.h")

# p6-2/p6-3: which level an event answers to, how a slider percentage becomes an
# amplitude, and what the engine reports while its effects load. No audio device
# and no asynchronous loading to wait on.
gamehq_add_test(tst_soundengine
    tst_soundengine.cpp
    "${CMAKE_SOURCE_DIR}/src/sound/SoundLoadTracker.cpp"
    "${CMAKE_SOURCE_DIR}/src/sound/SoundLoadTracker.h"
    "${CMAKE_SOURCE_DIR}/src/sound/SoundLevels.cpp"
    "${CMAKE_SOURCE_DIR}/src/sound/SoundLevels.h"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp")
# Qt Multimedia is linked for QtAudio::convertVolume only: it is a plain
# conversion function and opens no audio device.
target_link_libraries(tst_soundengine PRIVATE Qt6::Multimedia)

add_executable(launcher_argecho_fixture launcher_argecho_fixture.cpp)
target_link_options(launcher_argecho_fixture PRIVATE -static -municode)
target_link_libraries(launcher_argecho_fixture PRIVATE shell32)
set_target_properties(launcher_argecho_fixture PROPERTIES WIN32_EXECUTABLE FALSE)

gamehq_add_test(tst_launchercommandline
    tst_launchercommandline.cpp
    "${CMAKE_SOURCE_DIR}/src/launcher/LauncherCommandLine.cpp")
target_compile_definitions(tst_launchercommandline PRIVATE
    LAUNCHER_ARGECHO_FIXTURE="$<TARGET_FILE:launcher_argecho_fixture>")
add_dependencies(tst_launchercommandline launcher_argecho_fixture)

gamehq_add_test(tst_launcherlocalization
    tst_launcherlocalization.cpp
    "${CMAKE_SOURCE_DIR}/src/launcher/LauncherLocalization.cpp"
    "${CMAKE_SOURCE_DIR}/src/launcher/LauncherStrings.rc")
target_compile_definitions(tst_launcherlocalization PRIVATE
    GAMEHQ_LOCALES_JSON="${CMAKE_SOURCE_DIR}/i18n/locales.json"
    LAUNCHER_MAIN_SOURCE="${CMAKE_SOURCE_DIR}/src/launcher/LauncherMain.cpp"
    LAUNCHER_RC_SOURCE="${CMAKE_SOURCE_DIR}/src/launcher/LauncherStrings.rc"
    LAUNCHER_CMAKE_SOURCE="${CMAKE_SOURCE_DIR}/src/CMakeLists.txt"
    LAUNCHER_PACKAGE_SOURCE="${CMAKE_SOURCE_DIR}/packaging/assemble-package.ps1")

gamehq_add_test(tst_updatedownloader
    tst_updatedownloader.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/UpdateDownloader.cpp")
target_link_libraries(tst_updatedownloader PRIVATE Qt6::Network gamehq_test_release_signer)

gamehq_add_test(tst_updatepreflight
    tst_updatepreflight.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/UpdatePreflight.cpp")

gamehq_add_test(tst_hdrtonemap
    tst_hdrtonemap.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/hdr/HdrToneMapMath.cpp")

gamehq_add_test(tst_hdrcapabilities
    tst_hdrcapabilities.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/HdrCapabilities.cpp")
target_link_libraries(tst_hdrcapabilities PRIVATE
    user32 dxgi ole32 mfplat mfuuid mf)

# GPU smoke test (t24): needs a real D3D11 device, so it is not "pure logic"
# like the tests above — it self-skips via QSKIP when no D3D11 hardware
# device or no FP16 support is available (see the test file header comment).
gamehq_add_test(tst_hdrgputonemap
    tst_hdrgputonemap.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/hdr/HdrToneMapMath.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/hdr/GpuToneMapper.cpp")
target_link_libraries(tst_hdrgputonemap PRIVATE d3d11 d3dcompiler)

gamehq_add_test(tst_updateinstaller
    tst_updateinstaller.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/UpdateInstaller.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/UpdateDownloader.cpp"
    "${CMAKE_SOURCE_DIR}/src/updater/UpdaterTransaction.cpp"
    "${CMAKE_SOURCE_DIR}/src/core/UpdaterHandshake.cpp")
target_link_libraries(tst_updateinstaller PRIVATE Qt6::Network gamehq_test_release_signer shell32 ole32)

gamehq_add_test(tst_updatertransaction
    tst_updatertransaction.cpp
    "${CMAKE_SOURCE_DIR}/src/core/UpdaterHandshake.cpp"
    "${CMAKE_SOURCE_DIR}/src/updater/UpdaterDataSnapshot.cpp"
    "${CMAKE_SOURCE_DIR}/src/updater/UpdaterSwap.cpp"
    "${CMAKE_SOURCE_DIR}/src/updater/UpdaterHealth.cpp"
    "${CMAKE_SOURCE_DIR}/src/updater/UpdaterRecovery.cpp"
    "${CMAKE_SOURCE_DIR}/src/core/UpdateMaintenance.cpp"
    "${CMAKE_SOURCE_DIR}/src/updater/UpdaterStaging.cpp"
    "${CMAKE_SOURCE_DIR}/src/updater/UpdaterTransaction.cpp"
    "${CMAKE_SOURCE_DIR}/src/launcher/UpdaterPromotion.cpp")
add_executable(updater_health_fixture updater_health_fixture.cpp)
target_link_options(updater_health_fixture PRIVATE -static -municode)
# UPDATER_EXE drives the transaction behaviour over synthetic signed releases,
# so it is the TEST-ONLY trust twin. PRODUCTION_UPDATER_EXE is the helper the
# release actually ships: the suite asserts that it refuses exactly the same
# material, which is what proves the test key never reaches a shipped binary.
target_compile_definitions(tst_updatertransaction PRIVATE
    LAUNCHER_EXE="$<TARGET_FILE:GameHQLauncher>"
    UPDATER_EXE="$<TARGET_FILE:updater_test_trust_fixture>"
    PRODUCTION_UPDATER_EXE="$<TARGET_FILE:GameHQUpdater>"
    HEALTH_FIXTURE_EXE="$<TARGET_FILE:updater_health_fixture>"
    GAMEHQ_UPDATER_VERSION="${GAMEHQ_VERSION_FULL}")
add_dependencies(tst_updatertransaction GameHQLauncher GameHQUpdater updater_test_trust_fixture
                 updater_health_fixture)
target_link_libraries(tst_updatertransaction PRIVATE miniz bcrypt shell32 ole32 Qt6::Sql gamehq_test_release_signer)

# The end-to-end updater tests drive real child processes through swap,
# rollback and recovery, so they need more than the default bound - especially
# on a shared CI runner.
set_tests_properties(tst_updatertransaction tst_updateinstaller PROPERTIES TIMEOUT 600)
set_tests_properties(tst_integrationservice tst_integrationclient
                     tst_portableprofileimporter PROPERTIES TIMEOUT 300)

# Synthetic IDs live only in this test target. They exercise the same ID-based
# lrelease/resource path as production without polluting the en-US app catalog.
gamehq_add_test(tst_localizationcatalog
    tst_localizationcatalog.cpp)
target_compile_definitions(tst_localizationcatalog PRIVATE
    GAMEHQ_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
gamehq_add_id_translations(tst_localizationcatalog
    TS_FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_test_en_US.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_test_pl_PL.ts"
        "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_en_US.ts"
        "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_th_TH.ts"
        "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_es_419.ts"
        "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_uk_UA.ts"
        "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_it_IT.ts"
    LUPDATE_OPTIONS -no-obsolete
)

# p4-7: inventory independently packaged runtimes and developer tools, then
# prove each one has an explicit native localization boundary.
add_test(NAME tst_auxiliarysurfaceaudit
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/i18n/test_auxiliary_surfaces.py")
set_tests_properties(tst_auxiliarysurfaceaudit PROPERTIES TIMEOUT 30)

# t4 / LANG-04J: the production registry, synchronized fallback catalogs,
# generated state, resources, aliases, and pseudo-locale boundary stay aligned.
add_test(NAME tst_launchportfolio
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/i18n/test_launch_portfolio.py")
set_tests_properties(tst_launchportfolio PROPERTIES TIMEOUT 30)

add_test(NAME tst_innolanguages
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_SOURCE_DIR}/tools/i18n/test_inno_languages.py")
set_tests_properties(tst_innolanguages PROPERTIES TIMEOUT 30)

gamehq_add_test(tst_languagemanager
    tst_languagemanager.cpp
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LanguageManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/StartupLocalization.cpp")
gamehq_add_id_translations(tst_languagemanager
    TS_FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_en_US.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_de_DE.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_pl_PL.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_zh_Hans.ts"
        "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_en_US.ts"
        "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_th_TH.ts"
        "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_es_419.ts"
        "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_uk_UA.ts"
        "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_it_IT.ts"
    LUPDATE_OPTIONS -no-obsolete
)
qt_add_resources(tst_languagemanager "language_manager_fixtures"
    PREFIX "/i18n"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n"
    FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/locales-test.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/corrupt.qm"
)
qt_add_resources(tst_languagemanager "production_locale_manifest"
    PREFIX "/i18n"
    BASE "${CMAKE_SOURCE_DIR}/i18n"
    FILES "${CMAKE_SOURCE_DIR}/i18n/locales.json"
)

gamehq_add_test(tst_pseudolocales
    tst_pseudolocales.cpp
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LanguageManager.cpp")
target_link_libraries(tst_pseudolocales PRIVATE Qt6::Gui Qt6::Quick)
target_compile_definitions(tst_pseudolocales PRIVATE
    GAMEHQ_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
gamehq_add_id_translations(tst_pseudolocales
    TS_FILES
        "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_en_US.ts"
        "${GAMEHQ_PSEUDO_I18N_DIR}/gamehq_en_XA.ts"
        "${GAMEHQ_PSEUDO_I18N_DIR}/gamehq_ar_XB.ts"
    LUPDATE_OPTIONS -no-obsolete)
qt_add_resources(tst_pseudolocales "pseudo_locale_manifest"
    PREFIX "/pseudo-i18n"
    BASE "${GAMEHQ_PSEUDO_I18N_DIR}"
    FILES "${GAMEHQ_PSEUDO_MANIFEST}")

gamehq_add_test(tst_languagepreference
    tst_languagepreference.cpp
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LanguageManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LanguagePreference.cpp")
gamehq_add_id_translations(tst_languagepreference
    TS_FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_en_US.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_pl_PL.ts"
    LUPDATE_OPTIONS -no-obsolete
)
qt_add_resources(tst_languagepreference "language_preference_fixtures"
    PREFIX "/i18n"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/locales-test.json"
)

gamehq_add_test(tst_liveretranslation
    tst_liveretranslation.cpp
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LanguageManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/tray/TrayIcon.cpp"
    "${CMAKE_SOURCE_DIR}/src/core/WindowPlacement.cpp"
    "${CMAKE_SOURCE_DIR}/src/tray/TrayIconRenderer.cpp"
    "${CMAKE_SOURCE_DIR}/src/tray/TrayStatus.cpp")
target_link_libraries(tst_liveretranslation PRIVATE Qt6::Quick Qt6::Widgets shcore)
target_compile_definitions(tst_liveretranslation PRIVATE
    GAMEHQ_VERSION="${GAMEHQ_VERSION_FULL}")
gamehq_add_id_translations(tst_liveretranslation
    TS_FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_en_US.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_pl_PL.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_zh_Hans.ts"
    LUPDATE_OPTIONS -no-obsolete
)
qt_add_resources(tst_liveretranslation "live_retranslation_fixtures"
    PREFIX "/i18n"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/locales-test.json"
)
set_tests_properties(tst_liveretranslation PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The catalog synchronizer is an explicit developer tool. This fixture test
# proves stable extraction/catalog bytes and check-mode failure without touching
# production source or translation catalogs.
add_test(NAME tst_i18nsync
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/i18n/test_sync.py"
        --lupdate "$<TARGET_FILE:Qt6::lupdate>")
set_tests_properties(tst_i18nsync PROPERTIES TIMEOUT 120)

add_test(NAME tst_i18npseudo
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/i18n/test_pseudo.py")
set_tests_properties(tst_i18npseudo PROPERTIES TIMEOUT 120)

add_test(NAME tst_i18nverify
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/i18n/test_verify.py")
set_tests_properties(tst_i18nverify PROPERTIES TIMEOUT 120)

# p7-1: the checked-in CI wiring remains offline and a stale generated locale
# fails with an artifact-specific diagnostic without rewriting the fixture.
add_test(NAME tst_i18nci
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/i18n/test_ci.py")
set_tests_properties(tst_i18nci PROPERTIES TIMEOUT 60)

add_test(NAME tst_package_localization
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/i18n/test_package_localization.py")
set_tests_properties(tst_package_localization PROPERTIES TIMEOUT 60)

# p8-2: deterministic merger for the per-locale runtime/package/installer
# evidence. The full artifact matrix is driven by the PowerShell entry point.
add_test(NAME tst_multilingualacceptancereport
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/i18n/test_multilingual_acceptance_report.py")
set_tests_properties(tst_multilingualacceptancereport PROPERTIES TIMEOUT 60)

add_test(NAME tst_i18nprotocol
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/i18n/test_protocol.py")
set_tests_properties(tst_i18nprotocol PROPERTIES TIMEOUT 120)

add_test(NAME tst_i18ndiff
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/i18n/test_check_diff.py")
set_tests_properties(tst_i18ndiff PROPERTIES TIMEOUT 120)

add_test(NAME tst_i18nselective
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/i18n/test_selective_translation.py"
        --lupdate "$<TARGET_FILE:Qt6::lupdate>")
set_tests_properties(tst_i18nselective PROPERTIES TIMEOUT 120)

# p6-1: the versioned release-note source contract and its generated bundles.
add_test(NAME tst_i18nreleasenotes
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/i18n/test_release_notes_generation.py")
set_tests_properties(tst_i18nreleasenotes PROPERTIES TIMEOUT 120)

# p6-4: publication documents are deterministic outputs of the same source and
# never an authoring source or an update-trust input.
add_test(NAME tst_i18npublication
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/i18n/test_release_publication.py")
set_tests_properties(tst_i18npublication PROPERTIES TIMEOUT 120)

# p6-5: one release-facing command verifies sources, generated bundles,
# publication output, UTF-8 and integrity metadata without network access.
add_test(NAME tst_releasenoteassets
    COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_SOURCE_DIR}/packaging/test-release-note-assets.ps1"
        -PythonExecutable "${Python3_EXECUTABLE}")
set_tests_properties(tst_releasenoteassets PROPERTIES TIMEOUT 180)

# p7-3: the one-command locale lifecycle and its contributor guide. Every
# mutating case runs against an isolated temporary root with a fixture locale.
add_test(NAME tst_i18nlocalelifecycle
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/i18n/test_locale_lifecycle.py")
set_tests_properties(tst_i18nlocalelifecycle PROPERTIES TIMEOUT 180)

# t37/A07: SDR screenshot readback against an off-screen pattern DC.
gamehq_add_test(tst_gdireadback
    tst_gdireadback.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/GdiReadback.cpp")
target_link_libraries(tst_gdireadback PRIVATE Qt6::Gui gdi32 user32)

# Real service entry points, deterministic update gate, no capture hardware.
gamehq_add_test(tst_captureacknowledgement
    tst_captureacknowledgement.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/FramePumpService.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/FramePumpPipeline.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplaySaveCoordinator.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ScreenshotService.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/GdiReadback.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/CaptureRequest.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/CaptureBorderState.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/CapturePublisher.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayBufferState.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/HdrCapabilities.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/hdr/GpuToneMapper.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/hdr/HdrToneMapMath.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/AudioCapture.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/AudioSourcePolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentRecorder.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/HwH264Encoder.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentLease.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayExporter.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/Fmp4Index.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/CaptureLocations.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/Paths.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/LegacyMigration.cpp"
    "${CMAKE_SOURCE_DIR}/src/games/GameDetector.cpp"
    "${CMAKE_SOURCE_DIR}/src/core/ProcessIdentity.cpp"
    "${CMAKE_SOURCE_DIR}/src/games/SteamAppLookup.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/ExternalGameContext.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp"
)
target_compile_definitions(tst_captureacknowledgement PRIVATE UNICODE _UNICODE)
target_link_libraries(tst_captureacknowledgement PRIVATE
    Qt6::Gui Qt6::Widgets Qt6::Network
    user32 gdi32 version winmm dwmapi windowsapp runtimeobject ole32 oleaut32
    d3d11 dxgi dxguid uuid d3dcompiler mfplat mfreadwrite mfuuid mf avrt ksuser mmdevapi)
# Worker startup sweeps its replay cache. Keep that cache isolated from user data.
set_target_properties(tst_captureacknowledgement PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/captureacknowledgement")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/tests/captureacknowledgement/portable.flag" CONTENT "")

# p1-5: real input dispatch and replay receipts, with synthetic device/state facts.
get_target_property(CONTROLLER_CLIP_INPUT_SOURCES tst_inputengineshutdown SOURCES)
list(REMOVE_ITEM CONTROLLER_CLIP_INPUT_SOURCES tst_inputengineshutdown.cpp)
get_target_property(CONTROLLER_CLIP_CAPTURE_SOURCES tst_captureacknowledgement SOURCES)
list(REMOVE_ITEM CONTROLLER_CLIP_CAPTURE_SOURCES tst_captureacknowledgement.cpp)
set(CONTROLLER_CLIP_SOURCES ${CONTROLLER_CLIP_INPUT_SOURCES} ${CONTROLLER_CLIP_CAPTURE_SOURCES})
list(REMOVE_DUPLICATES CONTROLLER_CLIP_SOURCES)
gamehq_add_test(tst_controllerclip_e2e tst_controllerclip_e2e.cpp ${CONTROLLER_CLIP_SOURCES})
get_target_property(CONTROLLER_CLIP_INPUT_LIBS tst_inputengineshutdown LINK_LIBRARIES)
get_target_property(CONTROLLER_CLIP_CAPTURE_LIBS tst_captureacknowledgement LINK_LIBRARIES)
target_link_libraries(tst_controllerclip_e2e PRIVATE ${CONTROLLER_CLIP_INPUT_LIBS} ${CONTROLLER_CLIP_CAPTURE_LIBS})
target_include_directories(tst_controllerclip_e2e PRIVATE "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")
target_compile_definitions(tst_controllerclip_e2e PRIVATE UNICODE _UNICODE)
set_target_properties(tst_controllerclip_e2e PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/controllerclip")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/tests/controllerclip/portable.flag" CONTENT "")

# cpo-p05: preset switching at safe input boundaries. Same synthetic backends and
# the same real InputEngine/BindingRuntime the controller clip E2E drives.
get_target_property(PRESET_SWITCH_SOURCES tst_inputengineshutdown SOURCES)
list(REMOVE_ITEM PRESET_SWITCH_SOURCES tst_inputengineshutdown.cpp)
gamehq_add_test(tst_presetswitch tst_presetswitch.cpp ${PRESET_SWITCH_SOURCES})
get_target_property(PRESET_SWITCH_LIBS tst_inputengineshutdown LINK_LIBRARIES)
target_link_libraries(tst_presetswitch PRIVATE ${PRESET_SWITCH_LIBS})
target_include_directories(tst_presetswitch PRIVATE "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")
target_compile_definitions(tst_presetswitch PRIVATE UNICODE _UNICODE)

# cpo-o06e: the release handoff's source, at the input layer. Same engine stack
# as the preset-switch suite (it drives the production edge publisher through a
# synthetic XInput backend), so what is asserted is the engine's real bookkeeping
# rather than a copy of it.
gamehq_add_test(tst_inputreleasehandoff tst_inputreleasehandoff.cpp ${PRESET_SWITCH_SOURCES}
    "${CMAKE_SOURCE_DIR}/src/gameinput/NeutralHandoff.cpp")
target_link_libraries(tst_inputreleasehandoff PRIVATE ${PRESET_SWITCH_LIBS})
target_include_directories(tst_inputreleasehandoff PRIVATE "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")
target_compile_definitions(tst_inputreleasehandoff PRIVATE UNICODE _UNICODE)
# 47 cases of real-time hold and release timing: about 95 s on an idle machine
# (Qt 6.8.3 and 6.11.3 alike), which went past the default 120 s under load.
set_tests_properties(tst_inputreleasehandoff PROPERTIES TIMEOUT 300)

# t41/A11: shutdown waits report and never abandon.
gamehq_add_test(tst_shutdownwait tst_shutdownwait.cpp)

# t40/A10: per-controller state across thousands of weak reconnects.
gamehq_add_test(tst_controllerstatelifetime tst_controllerstatelifetime.cpp ${PRESET_SWITCH_SOURCES}
    "${CMAKE_SOURCE_DIR}/src/gameinput/NeutralHandoff.cpp")
target_link_libraries(tst_controllerstatelifetime PRIVATE ${PRESET_SWITCH_LIBS})
target_include_directories(tst_controllerstatelifetime PRIVATE "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")
target_compile_definitions(tst_controllerstatelifetime PRIVATE UNICODE _UNICODE)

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

# aud3-b3: GameDetector's capture policy (shouldCapture per capture.mode,
# sameCaptureTarget, the pure retention exits) from synthetic window facts.
# No window, no foreground change, no game process.
gamehq_add_test(tst_gamedetectorpolicy
    tst_gamedetectorpolicy.cpp
    "${CMAKE_SOURCE_DIR}/src/games/GameDetector.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/core/ProcessIdentity.cpp"
    "${CMAKE_SOURCE_DIR}/src/games/SteamAppLookup.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/ExternalGameContext.cpp")
target_link_libraries(tst_gamedetectorpolicy PRIVATE user32 version)
target_compile_definitions(tst_gamedetectorpolicy PRIVATE UNICODE _UNICODE)

# cpo-p07: the game session IS the mapping game context. Same engine/runtime
# sources as the switch suite, plus the real CurrentGameService session identity,
# the GameDetector it reads, and the session->engine binder.
gamehq_add_test(tst_gamesessionpresets
    tst_gamesessionpresets.cpp
    ${PRESET_SWITCH_SOURCES}
    "${CMAKE_SOURCE_DIR}/src/input/GameSessionPresetBinder.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/CurrentGameService.cpp"
    "${CMAKE_SOURCE_DIR}/src/games/GameDetector.cpp"
    "${CMAKE_SOURCE_DIR}/src/core/ProcessIdentity.cpp"
    "${CMAKE_SOURCE_DIR}/src/games/SteamAppLookup.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/ExternalGameContext.cpp")
target_link_libraries(tst_gamesessionpresets PRIVATE ${PRESET_SWITCH_LIBS} version)
target_include_directories(tst_gamesessionpresets PRIVATE
    "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")
target_compile_definitions(tst_gamesessionpresets PRIVATE UNICODE _UNICODE)

# p3-4: real Media Foundation decode/export plus worker handoff and gallery identity.
get_target_property(GAMEHQ_CAPTURE_TEST_SOURCES tst_captureacknowledgement SOURCES)
list(REMOVE_ITEM GAMEHQ_CAPTURE_TEST_SOURCES tst_captureacknowledgement.cpp)
gamehq_add_test(tst_replaythumbnail tst_replaythumbnail.cpp ${GAMEHQ_CAPTURE_TEST_SOURCES})
get_target_property(GAMEHQ_CAPTURE_TEST_LIBRARIES tst_captureacknowledgement LINK_LIBRARIES)
target_link_libraries(tst_replaythumbnail PRIVATE ${GAMEHQ_CAPTURE_TEST_LIBRARIES})
target_compile_definitions(tst_replaythumbnail PRIVATE UNICODE _UNICODE
    REPLAY_THUMB_FIXTURE="${CMAKE_SOURCE_DIR}/tests/fixtures/replay-thumbnail.mp4"
    REPLAY_CLIENT_FIXTURE="${CMAKE_SOURCE_DIR}/tests/fixtures/replay-client.mp4")
set_target_properties(tst_replaythumbnail PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/replaythumbnail")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/tests/replaythumbnail/portable.flag" CONTENT "")

gamehq_add_test(tst_notificationcenter tst_notificationcenter.cpp
    "${CMAKE_SOURCE_DIR}/src/notify/NotificationCenter.cpp"
    "${CMAKE_SOURCE_DIR}/src/notify/ToastModel.cpp")
target_link_libraries(tst_notificationcenter PRIVATE Qt6::Quick user32)
target_compile_definitions(tst_notificationcenter PRIVATE
    GAMEHQ_APP_SOURCE="${CMAKE_SOURCE_DIR}/src/app/App_CaptureWiring.cpp")

# Toast capture exclusion: the real NotificationCenter drives a solid-colour
# stub ToastWindow and the test judges screen-DC BitBlt pixels. Never activates.
gamehq_add_test(tst_toastcaptureexclusion tst_toastcaptureexclusion.cpp
    "${CMAKE_SOURCE_DIR}/src/notify/NotificationCenter.cpp"
    "${CMAKE_SOURCE_DIR}/src/notify/ToastModel.cpp")
target_link_libraries(tst_toastcaptureexclusion PRIVATE Qt6::Quick Qt6::Qml user32 gdi32)
file(GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/toast_capture_module/qmldir"
    CONTENT "module GameHQ
ToastWindow 1.0 ToastWindow.qml
")
qt_add_resources(tst_toastcaptureexclusion "toast_capture_module"
    PREFIX "/qt/qml/GameHQ"
    BASE "${CMAKE_CURRENT_BINARY_DIR}/toast_capture_module"
    FILES "${CMAKE_CURRENT_BINARY_DIR}/toast_capture_module/qmldir")
qt_add_resources(tst_toastcaptureexclusion "toast_capture_qml"
    PREFIX "/qt/qml/GameHQ"
    BASE "${CMAKE_SOURCE_DIR}/tests/fixtures/toast-capture"
    FILES "${CMAKE_SOURCE_DIR}/tests/fixtures/toast-capture/ToastWindow.qml")

# cpo-o05: native overlay acceptance. The overlay window, manager and presenter
# are the shipped sources (OverlayManager, OverlayPresenter, OverlayLifetimePolicy,
# ForegroundApi) and the QML is embedded from src/ui/qml unchanged; the other
# process in the test is a borderless Win32 fixture window driven through a
# registered message (tests/overlay_target_fixture.cpp).
add_executable(overlay_target_fixture overlay_target_fixture.cpp)
target_link_options(overlay_target_fixture PRIVATE -static -municode)
target_link_libraries(overlay_target_fixture PRIVATE user32)
set_target_properties(overlay_target_fixture PROPERTIES WIN32_EXECUTABLE TRUE)

gamehq_add_test(tst_overlaynative
    tst_overlaynative.cpp
    "${CMAKE_SOURCE_DIR}/src/notify/NotificationCenter.cpp"
    "${CMAKE_SOURCE_DIR}/src/notify/ToastModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/ForegroundAcquirer.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/ForegroundApi.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/OverlayFocusTrace.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/OverlayLifetimePolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/OverlayManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/OverlayManager_Close.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/OverlayManager_ExternalApp.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/OverlayManager_GameWindow.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/OverlayManager_Probe.cpp"
    "${CMAKE_SOURCE_DIR}/src/core/ProcessIdentity.cpp"
    "${CMAKE_SOURCE_DIR}/src/overlay/OverlayPresenter.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/NeutralHandoff.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/NeutralHandoffRunner.cpp"
    "${CMAKE_SOURCE_DIR}/src/gameinput/IsolationCapability.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp")
target_link_libraries(tst_overlaynative PRIVATE Qt6::Gui Qt6::Quick Qt6::Qml Qt6::Multimedia user32 dwmapi)
target_compile_definitions(tst_overlaynative PRIVATE
    GAMEHQ_TARGET_FIXTURE="$<TARGET_FILE:overlay_target_fixture>")
add_dependencies(tst_overlaynative overlay_target_fixture)
# Ten native window scenarios, each of which builds a QML engine, spawns or
# drives a second process and waits on real foreground transitions.
set_tests_properties(tst_overlaynative PROPERTIES TIMEOUT 600)

# The harness must drive the shipped overlay, not a copy of it: the real QML
# files are embedded under the same module URI the app uses ("GameHQ") through
# an explicit resource tree, with the qmldir listing the module's singletons.
file(GENERATE
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/overlay_qml_module/qmldir"
    CONTENT "module GameHQ\nsingleton Theme 1.0 Theme.qml\nsingleton Brand 1.0 Brand.qml\nOverlayWindow 1.0 OverlayWindow.qml\nToastWindow 1.0 ToastWindow.qml\n")
qt_add_resources(tst_overlaynative "overlay_qml_module"
    PREFIX "/qt/qml/GameHQ"
    BASE "${CMAKE_CURRENT_BINARY_DIR}/overlay_qml_module"
    FILES "${CMAKE_CURRENT_BINARY_DIR}/overlay_qml_module/qmldir")
qt_add_resources(tst_overlaynative "overlay_qml"
    PREFIX "/qt/qml/GameHQ"
    BASE "${CMAKE_SOURCE_DIR}/src/ui/qml"
    FILES
        "${CMAKE_SOURCE_DIR}/src/ui/qml/OverlayWindow.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/ToastWindow.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/Toast.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/ShareDialog.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/OverlayViewer.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/PinGlyph.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/Theme.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/Brand.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/ScaledSurface.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/SidebarItem.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/SidebarModeButton.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/SidebarResizeHandle.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/OverlaySidebar.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/CaptureTile.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/VideoBadge.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/TileIconButton.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/OverlayCaptureStrip.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/OverlayLayoutPanel.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/InternalOverlayPanelHost.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/AppScrollBar.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/SettingsPageHeader.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/SettingsPage.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/AccentButton.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/Lightbox.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/MediaStage.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/PlayerControls.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/OverlayPreview.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/DialogShell.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/ConfirmDialog.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/OverlayFooter.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/OverlayActionMenu.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/helpers/SidebarCategories.js"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/helpers/PadNav.js"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/Skin.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/DarkSkin.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/LightSkin.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/HighContrastSkin.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/MidnightSkin.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/EmeraldSkin.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/HarborSkin.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/CarbonSkin.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/CobaltSkin.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/SynthwaveSkin.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/NordSkin.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/DraculaSkin.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/GruvboxSkin.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/themes/ObsidianSkin.qml")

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

# Telegram Integrated runtime loader (t22). The fake DLLs stand in for
# tdjson.dll and are placed next to the test exe, so the loader is exercised
# against real LoadLibrary behaviour without shipping any TDLib code.
foreach(_variant IN ITEMS ok oldver partial)
    add_library(fake_tdjson_${_variant} SHARED fake_tdjson.cpp)
    set_target_properties(fake_tdjson_${_variant} PROPERTIES PREFIX "")
    target_link_options(fake_tdjson_${_variant} PRIVATE -static)
endforeach()
target_compile_definitions(fake_tdjson_oldver PRIVATE FAKE_TD_VERSION="1.0.0")
target_compile_definitions(fake_tdjson_partial PRIVATE FAKE_TD_OMIT_SEND)
gamehq_add_test(tst_tdruntime
    tst_tdruntime.cpp
    "${CMAKE_SOURCE_DIR}/src/telegram/TdRuntime.cpp")
add_dependencies(tst_tdruntime fake_tdjson_ok fake_tdjson_oldver fake_tdjson_partial)

# TDLib receive-thread ownership: a late td_receive must not outlive stop()
# unsafely (aud-b9).
gamehq_add_test(tst_tdjsontransport
    tst_tdjsontransport.cpp
    "${CMAKE_SOURCE_DIR}/src/telegram/TdTransport.h"
    "${CMAKE_SOURCE_DIR}/src/telegram/TdJsonTransport.cpp")

# Telegram Integrated auth/session lifecycle (t23) against a scripted TDLib.
gamehq_add_test(tst_telegramaccount
    tst_telegramaccount.cpp
    FakeTdTransport.h
    "${CMAKE_SOURCE_DIR}/src/telegram/TdTransport.h"
    "${CMAKE_SOURCE_DIR}/src/telegram/TelegramAccount.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareSecurity.cpp")
target_link_libraries(tst_telegramaccount PRIVATE advapi32)
set_tests_properties(tst_telegramaccount PROPERTIES TIMEOUT 180)

# Telegram Integrated targets and sending (t24) against a scripted TDLib.
gamehq_add_test(tst_telegramprovider
    tst_telegramprovider.cpp
    FakeTdTransport.h
    "${CMAKE_SOURCE_DIR}/src/telegram/TdTransport.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/telegram/TdRuntime.cpp"
    "${CMAKE_SOURCE_DIR}/src/telegram/TelegramAccount.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/TelegramIntegratedProvider.cpp")
target_link_libraries(tst_telegramprovider PRIVATE advapi32)
set_tests_properties(tst_telegramprovider PROPERTIES TIMEOUT 180)

# Telegram Integrated must not be reachable from a standard build (t25): the
# wiring helper is compiled exactly as in the app, with the same gate.
gamehq_add_test(tst_telegramgate
    tst_telegramgate.cpp
    "${CMAKE_SOURCE_DIR}/src/share/TelegramWiring.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/TelegramDesktopProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp")
target_compile_definitions(tst_telegramgate PRIVATE
    GAMEHQ_TELEGRAM_INTEGRATED_BUILD=$<BOOL:${GAMEHQ_TELEGRAM_INTEGRATED}>)
target_link_libraries(tst_telegramgate PRIVATE advapi32 shell32 user32)

# Sharing as a first-class Settings page (t26): navigation, Capture free of
# Share controls, per-method toggles and configuration surviving disable.
gamehq_add_test(tst_sharesettings
    tst_sharesettings.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/NavigationState.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/TelegramDesktopProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordDesktopProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordWebhookProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordWebhookStore.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordWebhookUpload.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/ClipboardShareProvider.cpp")
target_compile_definitions(tst_sharesettings PRIVATE GAMEHQ_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(tst_sharesettings PRIVATE Qt6::Gui Qt6::Network advapi32 shell32 user32)

# Compile the exact production policy under both channel defaults.
foreach(hid_default IN ITEMS 0 1)
    gamehq_add_test(tst_sonyhidpolicy_${hid_default} tst_sonyhidpolicy.cpp)
    target_compile_definitions(tst_sonyhidpolicy_${hid_default} PRIVATE
        GAMEHQ_SONY_HID_READER_DEFAULT=${hid_default}
        GAMEHQ_EXPECTED_HID_DEFAULT=${hid_default})
endforeach()

# Issue #38: the tray status model and the badge/replace/static icon renderer.
# Pure model plus QPainter only — no QSystemTrayIcon, no database, no game
# process. Qt6::Gui is linked for QIcon/QPixmap; the test opens no window.
gamehq_add_test(tst_traystatus
    tst_traystatus.cpp
    "${CMAKE_SOURCE_DIR}/src/tray/TrayStatus.cpp"
    "${CMAKE_SOURCE_DIR}/src/tray/TrayIconRenderer.cpp")
target_compile_definitions(tst_traystatus PRIVATE
    GAMEHQ_VERSION="${GAMEHQ_VERSION_FULL}")
target_link_libraries(tst_traystatus PRIVATE Qt6::Gui)

# Game identity is shared by these fixtures, including targets built from
# copied input and capture source lists. Keep the dependency explicit.
foreach(target IN ITEMS
        tst_actioncatalog
        tst_bindingeditor
        tst_bindingmigration
        tst_captureacknowledgement
        tst_capturecommitoutcome
        tst_capturedatabaserepair
        tst_capturefilesync
        tst_capturescanner
        tst_captureiconrefresh
        tst_capturelibrarydeletion
        tst_controlleracceptance
        tst_controllerclip_e2e
        tst_controllerstatelifetime
        tst_galleryscale
        tst_gamedetectorpolicy
        tst_gameidentity
        tst_gameinputrouter
        tst_gamemetadatabackfill
        tst_gamepins
        tst_gamerowrepair
        tst_gamesessionpresets
        tst_inputengineshutdown
        tst_inputreleasehandoff
        tst_mappingassignmentresolver
        tst_mappingpresetmodel
        tst_mappingpresetsection
        tst_mappingpresetstorage
        tst_presetmaterializer
        tst_presetswitch
        tst_replaythumbnail
        tst_thumbnailscheduler
    )
    target_link_libraries(${target} PRIVATE gamehq_game_identity)
endforeach()
