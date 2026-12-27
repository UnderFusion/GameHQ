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
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LanguageManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LanguagePreference.cpp")
target_link_libraries(tst_languagepreference PRIVATE gamehq_config)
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
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LanguageManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/tray/TrayIcon.cpp"
    "${CMAKE_SOURCE_DIR}/src/core/WindowPlacement.cpp"
    "${CMAKE_SOURCE_DIR}/src/tray/TrayIconRenderer.cpp"
    "${CMAKE_SOURCE_DIR}/src/tray/TrayStatus.cpp")
target_link_libraries(tst_liveretranslation PRIVATE gamehq_config gamehq_input_values Qt6::Quick Qt6::Widgets shcore)
target_compile_definitions(tst_liveretranslation PRIVATE
    GAMEHQ_VERSION="${GAMEHQ_VERSION_FULL}")
gamehq_add_id_translations(tst_liveretranslation
    TS_FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_en_US.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_pl_PL.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_zh_Hans.ts"
    LUPDATE_OPTIONS -no-obsolete
    LUPDATE_EXTRA_TARGETS gamehq_input_values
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

# Packaging must refuse a tree that differs from the commit it publishes.
add_test(NAME tst_cleansource
    COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_SOURCE_DIR}/packaging/test-clean-source.ps1")
set_tests_properties(tst_cleansource PROPERTIES TIMEOUT 180)

# p7-3: the one-command locale lifecycle and its contributor guide. Every
# mutating case runs against an isolated temporary root with a fixture locale.
add_test(NAME tst_i18nlocalelifecycle
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/i18n/test_locale_lifecycle.py")
set_tests_properties(tst_i18nlocalelifecycle PROPERTIES TIMEOUT 180)
