gamehq_add_test(tst_versionnumber
    tst_versionnumber.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/VersionNumber.cpp")

gamehq_add_test(tst_remotereleasenotes
    tst_remotereleasenotes.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/RemoteReleaseNotes.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/ReleaseCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/VersionNumber.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/ReleaseNotes.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp")
target_link_libraries(tst_remotereleasenotes PRIVATE Qt6::Network)

gamehq_add_test(tst_releasenotes
    tst_releasenotes.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/ReleaseNotes.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp")
target_compile_definitions(tst_releasenotes PRIVATE
    GAMEHQ_RELEASE_NOTES_GENERATED_DIR="${CMAKE_SOURCE_DIR}/assets/release-notes/generated"
    GAMEHQ_RELEASE_NOTES_SOURCE_DIR="${CMAKE_SOURCE_DIR}/assets/release-notes"
    GAMEHQ_LOCALE_MANIFEST_FILE="${CMAKE_SOURCE_DIR}/i18n/locales.json")

# The About window's notes follow the UI language after reload().
gamehq_add_test(tst_releasenotesprovider
    tst_releasenotesprovider.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/ReleaseNotesProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/ReleaseNotes.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LanguageManager.cpp")
gamehq_add_id_translations(tst_releasenotesprovider
    TS_FILES
        "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_en_US.ts"
        "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_th_TH.ts"
    LUPDATE_OPTIONS -no-obsolete)
qt_add_resources(tst_releasenotesprovider "release_notes_locales"
    PREFIX "/i18n"
    BASE "${CMAKE_SOURCE_DIR}/i18n"
    FILES "${CMAKE_SOURCE_DIR}/i18n/locales.json")
qt_add_resources(tst_releasenotesprovider "release_notes_bundles"
    PREFIX "/release-notes/generated"
    BASE "${CMAKE_SOURCE_DIR}/assets/release-notes/generated"
    FILES
        "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.index.json"
        "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.en-US.json"
        "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.th-TH.json")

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
gamehq_enable_warnings(gamehq_test_release_signer)

gamehq_add_test(tst_releasemanifest tst_releasemanifest.cpp)
target_link_libraries(tst_releasemanifest PRIVATE gamehq_release_trust_testkeys)
target_compile_definitions(tst_releasemanifest PRIVATE
    GAMEHQ_RELEASE_VECTOR="${CMAKE_SOURCE_DIR}/tests/fixtures/release-trust/gamehq-test-vector.json")

gamehq_add_test(tst_updatemaintenance
    tst_updatemaintenance.cpp
    "${CMAKE_SOURCE_DIR}/src/core/UpdateMaintenance.cpp")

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
    "${CMAKE_SOURCE_DIR}/src/core/UpdateMaintenance.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/UpdateSchedule.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/ReleaseNotes.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp")
target_link_libraries(tst_updatediscovery PRIVATE Qt6::Network Qt6::Gui gamehq_test_release_signer)
target_compile_definitions(tst_updatediscovery PRIVATE GAMEHQ_UPDATE_SERVICE_TEST_HOOKS
    GAMEHQ_PUBLIC_RELEASES_TEST_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/public-releases-stable.json")

gamehq_add_test(tst_releasecatalog
    tst_releasecatalog.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/ReleaseCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/VersionNumber.cpp")

# Stand-in for app\GameHQ.exe: it reports the arguments Windows actually handed
# it, so the launcher's pass-through can be checked against a real process.
add_executable(launcher_argecho_fixture launcher_argecho_fixture.cpp)
target_link_options(launcher_argecho_fixture PRIVATE -static -municode)
target_link_libraries(launcher_argecho_fixture PRIVATE shell32)
set_target_properties(launcher_argecho_fixture PROPERTIES WIN32_EXECUTABLE FALSE)
gamehq_enable_warnings(launcher_argecho_fixture)

gamehq_add_test(tst_launchercommandline
    tst_launchercommandline.cpp
    "${CMAKE_SOURCE_DIR}/src/launcher/LauncherCommandLine.cpp")
target_compile_definitions(tst_launchercommandline PRIVATE
    LAUNCHER_ARGECHO_FIXTURE="$<TARGET_FILE:launcher_argecho_fixture>")
add_dependencies(tst_launchercommandline launcher_argecho_fixture)

gamehq_add_test(tst_updatedownloader
    tst_updatedownloader.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/UpdateDownloader.cpp")
target_link_libraries(tst_updatedownloader PRIVATE Qt6::Network gamehq_test_release_signer)

gamehq_add_test(tst_updatepreflight
    tst_updatepreflight.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/UpdatePreflight.cpp"
    "${CMAKE_SOURCE_DIR}/src/core/UpdateMaintenance.cpp")

gamehq_add_test(tst_updateinstaller
    tst_updateinstaller.cpp
    "${CMAKE_SOURCE_DIR}/src/updates/UpdateInstaller.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/UpdateDownloader.cpp"
    "${CMAKE_SOURCE_DIR}/src/updater/UpdaterTransaction.cpp"
    "${CMAKE_SOURCE_DIR}/src/core/UpdateMaintenance.cpp"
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
gamehq_enable_warnings(updater_health_fixture)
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
