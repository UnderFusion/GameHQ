# Pure policy test: no database, no Qt GUI. Covers the frozen decision order in
# BindingRelation that both the editor and the runtime depend on.
gamehq_add_test(tst_bindingrelation
    tst_bindingrelation.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingRelation.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp")
target_link_libraries(tst_bindingrelation PRIVATE gamehq_input_values)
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
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp")
target_link_libraries(tst_steaminputadvice PRIVATE gamehq_input_values Qt6::Sql)

# aud3-b3: the Settings > Input > Steam Input helper through injected providers
# and a fake Steam library in a temp folder: no Steam, no URL opened, no toast.
gamehq_add_test(tst_steaminputhelper
    tst_steaminputhelper.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/SteamInputHelper.cpp"
    "${CMAKE_SOURCE_DIR}/src/games/SteamAppLookup.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/SteamInputAdvice.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp")
target_link_libraries(tst_steaminputhelper PRIVATE gamehq_input_values gamehq_test_support Qt6::Sql)

# Pure model test: the trigger/gesture specs, their canonical serialization and
# the validation that guards the parse boundary. No database, no device.
gamehq_add_test(tst_bindingpattern
    tst_bindingpattern.cpp)
target_link_libraries(tst_bindingpattern PRIVATE gamehq_input_values)

# The recognizer's timing state machine, driven through a fake facts provider:
# no database, no device, no binding table.
gamehq_add_test(tst_inputpattern
    tst_inputpattern.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputPatternRecognizer.cpp")
target_link_libraries(tst_inputpattern PRIVATE gamehq_input_values)

# Clamping and the one-release migration behind the gesture timing settings.
gamehq_add_test(tst_gesturetiming
    tst_gesturetiming.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/GestureTiming.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputPatternRecognizer.cpp")
target_link_libraries(tst_gesturetiming PRIVATE gamehq_input_values)

gamehq_add_test(tst_controlleracceptance
    tst_controlleracceptance.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingRuntime.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingRelation.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputPatternRecognizer.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ProviderIntegration.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/CapabilityEventRouter.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/PhysicalControllerRegistry.cpp"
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
target_link_libraries(tst_controlleracceptance PRIVATE
    gamehq_input_values gamehq_paths Qt6::Sql Qt6::Gui Qt6::Widgets)

target_include_directories(tst_gameinputrouter PRIVATE
    "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")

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
    BindingRelation ContextOverrideCatalog InputPatternRecognizer
    ActionCatalog ControllerIdentity GestureTiming HotkeyManager
    DualSenseDevice DualSenseDevice_RawInputWindow DualSenseDevice_SourceArbitration
    DualSenseDevice_ReportDecoding SonyHidReader SonyReportQueue XInputDevice WinMMDevice RawInputApi HidCloakMonitor
    SelectiveRawHidFallback RawHidBindingCatalog ProviderIntegration
    PhysicalControllerRegistry CapabilityEventRouter ExtraButtonCatalog
    InputDiagnostics InputRateMonitor PerfTrace EventLoopStallMonitor
    DefaultBindings OverlayInputPolicy SteamInputAdvice GameInputRouter)
    target_sources(tst_inputengineshutdown PRIVATE "${CMAKE_SOURCE_DIR}/src/input/${unit}.cpp")
endforeach()
foreach(unit IN ITEMS ProductionGameInputApi GameInputWrapper
    GameInputFocusController
    GameInputEventQueue GameInputQtDispatcher)
    target_sources(tst_inputengineshutdown PRIVATE "${CMAKE_SOURCE_DIR}/src/gameinput/${unit}.cpp")
endforeach()
target_sources(tst_inputengineshutdown PRIVATE
    "${CMAKE_SOURCE_DIR}/src/capture/CaptureRequest.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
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
target_include_directories(tst_inputengineshutdown PRIVATE
    "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")
target_link_libraries(tst_inputengineshutdown PRIVATE
    gamehq_input_values gamehq_paths
    Qt6::Sql Qt6::Gui Qt6::Widgets user32 winmm cfgmgr32 hid)

gamehq_add_test(tst_bindingeditor
    tst_bindingeditor.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputPatternRecognizer.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingEditorModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingEditorModel_Persistence.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingEditorModel_AssignmentEditor.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingRelation.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingRuntime.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ControllerIdentity.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/RawHidBindingCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/SelectiveRawHidFallback.cpp"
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
target_link_libraries(tst_bindingeditor PRIVATE
    gamehq_input_values gamehq_paths Qt6::Sql Qt6::Gui Qt6::Widgets)
gamehq_add_id_translations(tst_bindingeditor
    TS_FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_en_US.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_pl_PL.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/i18n/gamehq_manager_zh_Hans.ts"
    LUPDATE_OPTIONS -no-obsolete
    LUPDATE_EXTRA_TARGETS gamehq_input_values
)

# Catalog/default-binding invariants: unique ids, no duplicate default slots,
# every default resolves to a real action and parses as a valid pattern.
# BindingResolver::defaultBindings() is static, but its translation unit talks
# to the database, hence the storage sources and Qt::Sql below.
gamehq_add_test(tst_actioncatalog
    tst_actioncatalog.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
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
target_link_libraries(tst_actioncatalog PRIVATE
    gamehq_input_values gamehq_paths Qt6::Sql Qt6::Gui Qt6::Widgets)

# Schema v3 -> v4 compatibility: every stored activation keeps its meaning.
gamehq_add_test(tst_bindingmigration
    tst_bindingmigration.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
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
target_link_libraries(tst_bindingmigration PRIVATE
    gamehq_input_values gamehq_paths Qt6::Sql Qt6::Gui Qt6::Widgets)

# Mapping-preset storage (schema v8): transactional CRUD, typed targets and the
# rollback guarantees a later migration has to trust (docs/mapping-presets.md).
gamehq_add_test(tst_mappingpresetstorage
    tst_mappingpresetstorage.cpp
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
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
target_link_libraries(tst_mappingpresetstorage PRIVATE
    gamehq_input_values gamehq_paths Qt6::Sql Qt6::Gui Qt6::Widgets)

# Mapping-preset model (cpo-p06): the library/assignment facade, the reserved
# Built-in artifact, provenance-derived targets, adopt-and-mask and the
# runtime-refresh boundaries the Settings screen depends on.
gamehq_add_test(tst_mappingpresetmodel
    tst_mappingpresetmodel.cpp
    "${CMAKE_SOURCE_DIR}/src/input/MappingPresetModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/MappingAssignmentResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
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
target_link_libraries(tst_mappingpresetmodel PRIVATE
    gamehq_input_values gamehq_paths Qt6::Sql Qt6::Gui Qt6::Widgets)

# The real MappingPresetSection.qml driven by the real model: the cpo-p06
# acceptance review found the assignment picker dead in QML (the option list was
# returned instead of assigned to the bound property), which no C++ suite can
# see. This one loads the shipped QML file and inspects the controls.
gamehq_add_test(tst_mappingpresetsection
    tst_mappingpresetsection.cpp
    "${CMAKE_SOURCE_DIR}/src/input/MappingPresetModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/MappingAssignmentResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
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
target_link_libraries(tst_mappingpresetsection PRIVATE
    gamehq_input_values gamehq_paths Qt6::Sql Qt6::Gui Qt6::Widgets Qt6::Qml Qt6::Quick)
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
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/InputDiagnostics.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/MappingPresetMaterializer.cpp"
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
target_link_libraries(tst_presetmaterializer PRIVATE
    gamehq_input_values gamehq_paths Qt6::Sql Qt6::Gui Qt6::Widgets)

# Assignment resolution (cpo-p04): the winner rule game -> controller ->
# group_default -> builtin, with the source named and broken assignments
# stepping down the chain (docs/mapping-presets.md sections 4 and 7).
gamehq_add_test(tst_mappingassignmentresolver
    tst_mappingassignmentresolver.cpp
    "${CMAKE_SOURCE_DIR}/src/input/MappingAssignmentResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ActionCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/BindingResolver.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/DefaultBindings.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/OverlayInputPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ContextOverrideCatalog.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/ExtraButtonCatalog.cpp"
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
target_link_libraries(tst_mappingassignmentresolver PRIVATE
    gamehq_input_values gamehq_paths Qt6::Sql Qt6::Gui Qt6::Widgets)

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

# t40/A10: per-controller state across thousands of weak reconnects.
gamehq_add_test(tst_controllerstatelifetime tst_controllerstatelifetime.cpp ${PRESET_SWITCH_SOURCES}
    "${CMAKE_SOURCE_DIR}/src/gameinput/NeutralHandoff.cpp")
target_link_libraries(tst_controllerstatelifetime PRIVATE ${PRESET_SWITCH_LIBS})
target_include_directories(tst_controllerstatelifetime PRIVATE "${CMAKE_SOURCE_DIR}/third_party/gameinput/include")
target_compile_definitions(tst_controllerstatelifetime PRIVATE UNICODE _UNICODE)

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
