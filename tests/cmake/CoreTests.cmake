gamehq_add_test(tst_gameidentity tst_gameidentity.cpp)

# p7-1: every built-in key is explicitly live or restart-required. The policy
# stays pure; group tests prove mixed replay resets request one rebuild only.
gamehq_add_test(tst_settingsapplypolicy
    tst_settingsapplypolicy.cpp
    "${CMAKE_SOURCE_DIR}/src/config/SettingsApplyPolicy.cpp")
target_link_libraries(tst_settingsapplypolicy PRIVATE gamehq_config)

# Autostart ownership: a copy only removes the shared Run value it owns.
gamehq_add_test(tst_startupmanager
    tst_startupmanager.cpp
    "${CMAKE_SOURCE_DIR}/src/config/StartupManager.cpp")

gamehq_add_test(tst_configmanager
    tst_configmanager.cpp)
target_link_libraries(tst_configmanager PRIVATE gamehq_config)

gamehq_add_test(tst_gamepins
    tst_gamepins.cpp)

gamehq_add_test(tst_portableprofileimporter
    tst_portableprofileimporter.cpp
    "${CMAKE_SOURCE_DIR}/src/config/PortableProfileImporter.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/PortableProfileDestination.cpp")
target_link_libraries(tst_portableprofileimporter PRIVATE
    gamehq_storage
    gamehq_input_values gamehq_paths gamehq_game_identity
    Qt6::Sql Qt6::Widgets gamehq_release_trust gamehq_test_support)
set_tests_properties(tst_portableprofileimporter PROPERTIES TIMEOUT 300)

gamehq_add_test(tst_applicationmutex
    tst_applicationmutex.cpp
    "${CMAKE_SOURCE_DIR}/src/core/ApplicationMutex.cpp")

# aud3-b3: SettingsRouter's outcomes for the capture-root keys through the real
# CaptureLocations, in temporary folders. Use portable mode to keep test data
# by the executable. The startup key is not driven (it writes the user's Run key).
gamehq_add_test(tst_settingsrouter
    tst_settingsrouter.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/SettingsRouter.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/StartupManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/CaptureLocations.cpp")
target_link_libraries(tst_settingsrouter PRIVATE gamehq_config gamehq_paths gamehq_game_identity)
set_target_properties(tst_settingsrouter PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/settingsrouter")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/tests/settingsrouter/portable.flag" CONTENT "")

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
gamehq_enable_warnings(crashdump_fixture)

gamehq_add_test(tst_crashdump
    tst_crashdump.cpp
    "${CMAKE_SOURCE_DIR}/src/diagnostics/CrashDump.cpp")
target_compile_definitions(tst_crashdump PRIVATE
    CRASHDUMP_FIXTURE="$<TARGET_FILE:crashdump_fixture>")
add_dependencies(tst_crashdump crashdump_fixture)

# aud3-f14: adopting the library database from its former names never strands
# it behind an empty new file when the rename fails.
gamehq_add_test(tst_legacymigration
    tst_legacymigration.cpp)
target_link_libraries(tst_legacymigration PRIVATE gamehq_paths)

add_executable(process_identity_fixture process_identity_fixture.cpp)
target_link_options(process_identity_fixture PRIVATE -static -municode)
set_target_properties(process_identity_fixture PROPERTIES WIN32_EXECUTABLE FALSE)
gamehq_enable_warnings(process_identity_fixture)

gamehq_add_test(tst_processidentity
    tst_processidentity.cpp
    "${CMAKE_SOURCE_DIR}/src/core/ProcessIdentity.cpp")
target_compile_definitions(tst_processidentity PRIVATE
    PROCESS_IDENTITY_FIXTURE="$<TARGET_FILE:process_identity_fixture>")
add_dependencies(tst_processidentity process_identity_fixture)

gamehq_add_test(tst_storedpaths
    tst_storedpaths.cpp)
target_link_libraries(tst_storedpaths PRIVATE gamehq_paths)

# t41/A11: shutdown waits report and never abandon.
gamehq_add_test(tst_shutdownwait tst_shutdownwait.cpp)

# Production C++ includes, including indirect module cycles.
add_test(NAME tst_module_contract
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/testing/test_module_contract.py")
set_tests_properties(tst_module_contract PROPERTIES TIMEOUT 30)

# docs/settings-reference.md matches the keys, defaults and apply policy.
add_test(NAME tst_settingsreference
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/testing/test_settings_reference.py")
set_tests_properties(tst_settingsreference PROPERTIES TIMEOUT 30)
