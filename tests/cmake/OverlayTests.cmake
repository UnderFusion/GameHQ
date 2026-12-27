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
    "${CMAKE_SOURCE_DIR}/src/overlay/ForegroundApi.cpp")
target_link_libraries(tst_foregroundacquirer PRIVATE gamehq_input_diagnostics user32)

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
    tst_overlayinput.cpp)
target_link_libraries(tst_overlayinput PRIVATE gamehq_input_bindings gamehq_input_values)
# DefaultBindings.h reaches BindingResolver.h -> storage/CaptureDatabase.h; the
# <QSqlDatabase> include needs Qt::Sql on the include path even though no test
# here touches a database (same precedent as tst_gamerowrepair).
target_link_libraries(tst_overlayinput PRIVATE Qt6::Sql)

# The shell contract lives in the real QML, so this suite reads it
# from the source tree (left/right is seek-only; L1/R1 switches).
target_compile_definitions(tst_overlayinput PRIVATE
    GAMEHQ_SOURCE_DIR="${CMAKE_SOURCE_DIR}/src")

# cpo-o05: native overlay acceptance. The overlay window, manager and presenter
# are the shipped sources (OverlayManager, OverlayPresenter, OverlayLifetimePolicy,
# ForegroundApi) and the QML is embedded from src/ui/qml unchanged; the other
# process in the test is a borderless Win32 fixture window driven through a
# registered message (tests/overlay_target_fixture.cpp).
add_executable(overlay_target_fixture overlay_target_fixture.cpp)
target_link_options(overlay_target_fixture PRIVATE -static -municode)
target_link_libraries(overlay_target_fixture PRIVATE user32)
set_target_properties(overlay_target_fixture PROPERTIES WIN32_EXECUTABLE TRUE)
gamehq_enable_warnings(overlay_target_fixture)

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
    "${CMAKE_SOURCE_DIR}/src/gameinput/IsolationCapability.cpp")
target_link_libraries(tst_overlaynative PRIVATE gamehq_input_diagnostics Qt6::Gui Qt6::Quick Qt6::Qml Qt6::Multimedia user32 dwmapi)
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
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/ViewerCursor.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/PinGlyph.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/Theme.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/Brand.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/ScaledSurface.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/SidebarItem.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/SidebarRows.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/SidebarGameList.qml"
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
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/TabFence.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/DialogShell.qml"
        "${CMAKE_SOURCE_DIR}/src/ui/qml/components/DialogPromptText.qml"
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
