# Execute recent sidebar navigation and layout guards from production QML.
gamehq_add_test(tst_recentui tst_recentui.cpp)
target_link_libraries(tst_recentui PRIVATE Qt6::Qml)
target_compile_definitions(tst_recentui PRIVATE GAMEHQ_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

# Main-window controller routing with the real delete confirmation and focus.
gamehq_add_test(tst_maindeleteui tst_maindeleteui.cpp)
target_link_libraries(tst_maindeleteui PRIVATE Qt6::Quick Qt6::Qml)
target_compile_definitions(tst_maindeleteui PRIVATE GAMEHQ_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
set_tests_properties(tst_maindeleteui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")

# One gallery cursor for mouse, keyboard and controller (real sidebar and grid).
gamehq_add_test(tst_gallerycursor tst_gallerycursor.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/NavigationCursor.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/NavigationCursor.h"
    "${CMAKE_SOURCE_DIR}/src/ui/WindowChrome.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/WindowChrome.h"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayBufferState.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayBufferState.h")
find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)   # reports a monitor change to Qt
target_link_libraries(tst_gallerycursor PRIVATE Qt6::Quick Qt6::Qml Qt6::GuiPrivate shell32)
target_compile_definitions(tst_gallerycursor PRIVATE GAMEHQ_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
set_tests_properties(tst_gallerycursor PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")

# The main window's own frame, on real but never shown Win32 windows.
gamehq_add_test(tst_windowchrome tst_windowchrome.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/WindowChrome.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/WindowChrome.h")
target_link_libraries(tst_windowchrome PRIVATE Qt6::Quick shell32 advapi32)
qt_add_resources(tst_windowchrome "cursors"
    PREFIX "/cursors"
    BASE "${CMAKE_SOURCE_DIR}/assets/cursors"
    FILES
        "${CMAKE_SOURCE_DIR}/assets/cursors/grab.cur"
        "${CMAKE_SOURCE_DIR}/assets/cursors/grabbing.cur")
set_tests_properties(tst_windowchrome PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_QUICK_BACKEND=software")

gamehq_add_test(tst_aboutbetatoggle tst_aboutbetatoggle.cpp)
target_link_libraries(tst_aboutbetatoggle PRIVATE gamehq_config Qt6::Quick Qt6::Qml)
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
    gamehq_set_qt_test_defaults(tst_${suite})
endforeach()
set_tests_properties(tst_overlaypanels PROPERTIES ENVIRONMENT "QT_QUICK_BACKEND=software")

get_target_property(gamehq_runtime_qm_dir GameHQ GAMEHQ_RUNTIME_QM_DIRECTORY)
add_test(NAME tst_importcleanupui
    COMMAND "${GAMEHQ_QMLTESTRUNNER}"
        -input "${CMAKE_CURRENT_SOURCE_DIR}/qml/tst_importcleanupui.qml"
        -import "${CMAKE_CURRENT_SOURCE_DIR}/qml/imports" -platform offscreen
        -translation "${gamehq_runtime_qm_dir}/gamehq_pl_PL.qm"
        -o -,txt -o "${GAMEHQ_QT_TEST_REPORT_DIR}/tst_importcleanupui.xml,junitxml")
set_tests_properties(tst_importcleanupui PROPERTIES TIMEOUT 30 ENVIRONMENT "QT_QUICK_BACKEND=software")

gamehq_add_test(tst_navigationstate
    tst_navigationstate.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/NavigationState.cpp")
target_link_libraries(tst_navigationstate PRIVATE gamehq_config)

gamehq_add_test(tst_windowplacement
    tst_windowplacement.cpp
    "${CMAKE_SOURCE_DIR}/src/core/WindowPlacement.cpp")

# p6-2/p6-3: which level an event answers to, how a slider percentage becomes an
# amplitude, and what the engine reports while its effects load. No audio device
# and no asynchronous loading to wait on.
gamehq_add_test(tst_soundengine
    tst_soundengine.cpp
    "${CMAKE_SOURCE_DIR}/src/sound/SoundLoadTracker.cpp"
    "${CMAKE_SOURCE_DIR}/src/sound/SoundLoadTracker.h"
    "${CMAKE_SOURCE_DIR}/src/sound/SoundLevels.cpp"
    "${CMAKE_SOURCE_DIR}/src/sound/SoundLevels.h")
# Qt Multimedia is linked for QtAudio::convertVolume only: it is a plain
# conversion function and opens no audio device.
target_link_libraries(tst_soundengine PRIVATE gamehq_config Qt6::Multimedia)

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
add_test(NAME tst_theme_tokens
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/check_theme_tokens.py"
            "${CMAKE_SOURCE_DIR}")
set_tests_properties(tst_theme_tokens PROPERTIES TIMEOUT 30)

# The two Node guards read production QML text directly; neither launches the
# app. Node is optional on build machines, so a missing interpreter is reported
# as a skipped test case instead of an unregistered or silently green one.
find_program(GAMEHQ_NODE_EXECUTABLE NAMES node nodejs)
foreach(guard IN ITEMS scrollguards updatenotes)
    if(GAMEHQ_NODE_EXECUTABLE)
        add_test(NAME tst_${guard}
            COMMAND "${GAMEHQ_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tst_${guard}.cjs")
    else()
        add_test(NAME tst_${guard}
            COMMAND "${Python3_EXECUTABLE}" -c
                "import sys; print('SKIP: tst_${guard}.cjs not run, Node.js was not found'); sys.exit(77)")
    endif()
    set_tests_properties(tst_${guard} PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
endforeach()
