# Tests link narrow shared targets when available. Other fixtures compile only
# the sources they exercise and declare their platform dependencies explicitly.
find_package(Qt6 REQUIRED COMPONENTS Test)
find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)

set(GAMEHQ_QT_TEST_REPORT_DIR "${CMAKE_BINARY_DIR}/Testing/GameHQ-Qt")
file(MAKE_DIRECTORY "${GAMEHQ_QT_TEST_REPORT_DIR}")

# Header-only support for fixture helpers. Keep it separate from production
# dependencies and from the test-only signing trust.
add_library(gamehq_test_support INTERFACE)
target_include_directories(gamehq_test_support INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_sources(gamehq_test_support INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/support/FixtureFile.h")
target_link_libraries(gamehq_test_support INTERFACE Qt6::Core)

# Qt tests are not deployed with windeployqt. Prepend the kit's bin directory
# so CTest can run them without an ambient Qt PATH or Windows DLL error dialogs.
function(gamehq_set_qt_test_defaults name)
    set_tests_properties(${name} PROPERTIES
        TIMEOUT 120
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endfunction()

function(gamehq_add_test name)
    add_executable(${name} ${ARGN})
    target_include_directories(${name} PRIVATE
        "${CMAKE_SOURCE_DIR}/src"
        "${CMAKE_BINARY_DIR}/generated")
    target_link_libraries(${name} PRIVATE Qt6::Test)
    gamehq_enable_warnings(${name})
    # Console subsystem, explicitly: the app sets WIN32_EXECUTABLE project-wide,
    # and a GUI-subsystem test exe still passes but writes its results to a
    # console it does not have — ctest then reports a pass with no output.
    set_target_properties(${name} PROPERTIES WIN32_EXECUTABLE FALSE)
    add_test(NAME ${name} COMMAND ${name}
        -o -,txt -o "${GAMEHQ_QT_TEST_REPORT_DIR}/${name}.xml,junitxml")
    gamehq_set_qt_test_defaults(${name})
endfunction()

function(gamehq_test_library name)
    add_library(${name} STATIC ${ARGN})
    target_include_directories(${name} PRIVATE
        "${CMAKE_SOURCE_DIR}/src" "${CMAKE_BINARY_DIR}/generated")
    target_link_libraries(${name} PRIVATE Qt6::Test)
    target_compile_definitions(${name} PRIVATE UNICODE _UNICODE)
    gamehq_enable_warnings(${name})
endfunction()

# Keep these includes in the tests directory context for relative sources,
# fixture paths and generated resources. CaptureMediaTests uses the input
# support library from InputBindingTests for the controller-clip suite.
include(cmake/CoreTests.cmake)
include(cmake/UiTests.cmake)
include(cmake/InputDeviceTests.cmake)
include(cmake/InputBindingTests.cmake)
include(cmake/OverlayTests.cmake)
include(cmake/CaptureLibraryTests.cmake)
include(cmake/CaptureMediaTests.cmake)
include(cmake/IntegrationTests.cmake)
include(cmake/ShareTests.cmake)
include(cmake/UpdateTests.cmake)
include(cmake/LocalizationTests.cmake)

# Game identity is shared by these fixtures, including targets built from
# copied input and capture source lists. Keep the dependency explicit.
foreach(target IN ITEMS
        tst_actioncatalog
        tst_bindingeditor
        tst_bindingmigration
        tst_capturecommitoutcome
        tst_capturedatabaserepair
        tst_capturefilesync
        tst_capturescanner
        tst_captureiconrefresh
        tst_capturelibrarydeletion
        tst_controlleracceptance
        tst_galleryscale
        tst_gamedetectorpolicy
        tst_gameidentity
        tst_gameinputrouter
        tst_gamemetadatabackfill
        tst_gamepins
        tst_gamerowrepair
        tst_mappingassignmentresolver
        tst_mappingpresetmodel
        tst_mappingpresetsection
        tst_mappingpresetstorage
        tst_presetmaterializer
        tst_thumbnailscheduler
    )
    target_link_libraries(${target} PRIVATE gamehq_game_identity)
endforeach()
