add_library(gamehq_game_identity STATIC
    core/GameIdentity.cpp core/GameIdentity.h
    core/GamePins.cpp core/GamePins.h)
set_target_properties(gamehq_game_identity PROPERTIES AUTOMOC OFF AUTOUIC OFF)
target_include_directories(gamehq_game_identity PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(gamehq_game_identity PUBLIC Qt6::Core)
gamehq_enable_warnings(gamehq_game_identity)

# These Qt Core-only implementations do not use the executable's feature or
# platform defines. Build them once for the app and matching test fixtures.
add_library(gamehq_input_values STATIC
    input/ControlId.cpp input/ControlId.h
    input/BindingPattern.cpp input/BindingPattern.h
    input/ActionCatalog.cpp input/ActionCatalog.h
    input/ContextOverrideCatalog.cpp input/ContextOverrideCatalog.h
    input/OverlayInputPolicy.cpp input/OverlayInputPolicy.h)
set_target_properties(gamehq_input_values PROPERTIES AUTOMOC OFF AUTOUIC OFF)
target_include_directories(gamehq_input_values PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(gamehq_input_values PUBLIC Qt6::Core)
gamehq_enable_warnings(gamehq_input_values)

add_library(gamehq_paths STATIC
    config/Paths.cpp config/Paths.h
    config/LegacyMigration.cpp config/LegacyMigration.h)
set_target_properties(gamehq_paths PROPERTIES AUTOMOC OFF AUTOUIC OFF)
target_include_directories(gamehq_paths PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(gamehq_paths PUBLIC Qt6::Core)
gamehq_enable_warnings(gamehq_paths)

# The sources most test targets need, built once for the app and the tests.
# They see no app or test compile definitions: a source that depends on one
# (GAMEHQ_VERSION, a feature switch, a test hook) must stay out of these.
function(gamehq_add_common_library target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "SOURCES;LIBRARIES")
    add_library(${target} STATIC ${arg_SOURCES})
    target_include_directories(${target} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(${target} PUBLIC ${arg_LIBRARIES})
    gamehq_enable_warnings(${target})
endfunction()

gamehq_add_common_library(gamehq_config
    SOURCES config/ConfigManager.cpp config/ConfigManager.h
    LIBRARIES Qt6::Core)

gamehq_add_common_library(gamehq_input_diagnostics
    SOURCES input/InputDiagnostics.cpp input/InputDiagnostics.h
    LIBRARIES Qt6::Core)

gamehq_add_common_library(gamehq_storage
    SOURCES
        storage/CaptureDatabase.cpp storage/CaptureDatabase.h storage/LibraryRevision.h
        storage/CaptureDatabase_Migrations.cpp storage/CaptureDatabase_Bindings.cpp
        storage/CaptureDatabase_MappingPresets.cpp storage/SqlTransaction.h
        storage/CaptureDatabase_MappingPresetRows.cpp
        storage/CaptureDatabase_MappingAssignments.cpp
        storage/CaptureDatabase_MappingPresetSources.cpp
        storage/CaptureDatabase_MappingPresetDetail.h
        storage/CaptureQueries.cpp storage/CaptureQueries.h
        storage/GameIconCache.cpp storage/GameIconCache.h
        storage/GameMetadataBackfill.cpp storage/GameMetadataBackfill.h
        storage/GameRowRepair.cpp storage/GameRowRepair.h
    LIBRARIES gamehq_input_values gamehq_paths gamehq_game_identity
        Qt6::Sql Qt6::Gui Qt6::Widgets)

gamehq_add_common_library(gamehq_input_bindings
    SOURCES
        input/BindingResolver.cpp input/BindingResolver.h
        input/DefaultBindings.cpp input/DefaultBindings.h
        input/ExtraButtonCatalog.cpp input/ExtraButtonCatalog.h
    LIBRARIES gamehq_input_values gamehq_input_diagnostics gamehq_storage)

gamehq_add_common_library(gamehq_replay_export
    SOURCES
        capture/ReplayExporter.cpp capture/ReplayExporter.h
        capture/Fmp4Index.cpp capture/Fmp4Index.h
    LIBRARIES Qt6::Gui ole32 mfplat mfreadwrite mfuuid mf)

gamehq_add_common_library(gamehq_share
    SOURCES
        share/ShareTypes.cpp share/ShareTypes.h
        share/ShareProvider.h
        share/ShareProviderRegistry.cpp share/ShareProviderRegistry.h
        share/ShareService.cpp share/ShareService.h
        security/ShareSecurity.cpp security/ShareSecurity.h
    LIBRARIES gamehq_config advapi32)

qt_add_executable(GameHQ
    main.cpp
    app/App.cpp            app/App.h
    app/App_CaptureWiring.cpp app/CaptureWiring.h app/App_InputWiring.cpp
    app/App_ShareWiring.cpp app/App_UpdateWiring.cpp
    app/PackagedLocalizationProbe.cpp app/PackagedLocalizationProbe.h
    updates/ReleaseNotes.cpp   updates/ReleaseNotes.h
    config/StartupManager.cpp config/StartupManager.h
    capture/CapturePublisher.cpp capture/CapturePublisher.h
    capture/CaptureUtil.h
      capture/HdrCapabilities.cpp capture/HdrCapabilities.h capture/hdr/HdrStateResolver.h
    capture/ScreenshotService.cpp capture/ScreenshotService.h
    capture/WindowCaptureGeometry.h
    capture/FramePumpService.cpp capture/FramePumpService.h capture/wgc_shims.h
    capture/FramePumpPipeline.cpp capture/FramePumpPipeline.h capture/ReplaySaveCoordinator.cpp
    capture/CaptureBorderState.cpp capture/CaptureBorderState.h
    capture/CaptureRequest.cpp  capture/CaptureRequest.h
    capture/ReplayBufferState.cpp capture/ReplayBufferState.h
    capture/ReplayBufferOwners.h
    capture/hdr/HdrToneMapMath.cpp capture/hdr/HdrToneMapMath.h
    capture/hdr/GpuToneMapper.cpp capture/hdr/GpuToneMapper.h
    capture/AudioCapture.cpp capture/AudioCapture.h capture/wasapi_shims.h
    capture/AudioSourcePolicy.cpp capture/AudioSourcePolicy.h
    capture/AudioEndpointWatcher.cpp capture/AudioEndpointWatcher.h
    capture/CaptureTargetSelector.cpp capture/CaptureTargetSelector.h
    capture/CaptureSessionState.h capture/ReplayRetryPolicy.h
    capture/SegmentRecorder.cpp capture/SegmentRecorder.h
    capture/SegmentTimeline.cpp capture/SegmentTimeline.h
    capture/SegmentRing.cpp capture/SegmentRing.h
    capture/GpuFrameReader.cpp capture/GpuFrameReader.h
    capture/SinkWriterVideo.cpp capture/SinkWriterVideo.h
    capture/ReusedEncoderVideo.cpp capture/ReusedEncoderVideo.h capture/SegmentVideo.h
    capture/HwH264Encoder.cpp capture/HwH264Encoder.h
    capture/EncoderThread.cpp capture/EncoderThread.h
    capture/SegmentLease.cpp capture/SegmentLease.h capture/ReplayExportTask.h
    capture/ReplayCache.cpp capture/ReplayCache.h
    config/PortableProfileImporter.cpp config/PortableProfileImporter.h
    config/PortableProfileDestination.cpp config/PortableProfileDestination.h
    config/SettingsApplyPolicy.cpp config/SettingsApplyPolicy.h
    config/CaptureLocations.cpp config/CaptureLocations.h
    core/ApplicationMutex.cpp core/ApplicationMutex.h
    core/ProcessIdentity.cpp core/ProcessIdentity.h
    core/UpdateMaintenance.cpp core/UpdateMaintenance.h
    core/UpdaterHandshake.cpp core/UpdaterHandshake.h
    core/WindowPlacement.cpp core/WindowPlacement.h
    diagnostics/CrashDump.cpp diagnostics/CrashDump.h
    diagnostics/Logger.cpp diagnostics/Logger.h
    gameinput/GameInputEvent.h
    gameinput/IGameInputApi.h
    gameinput/GameInputFocusPolicy.h
    gameinput/GameInputFocusController.cpp gameinput/GameInputFocusController.h
    gameinput/GameInputEventQueue.cpp gameinput/GameInputEventQueue.h
    gameinput/GameInputQtDispatcher.cpp gameinput/GameInputQtDispatcher.h
    gameinput/GameInputWrapper.cpp gameinput/GameInputWrapper.h
    input/GameInputRouter.cpp input/GameInputRouter.h
    gameinput/ProductionGameInputApi.cpp gameinput/ProductionGameInputApi.h
    gameinput/GameInputLabelMap.h
    gameinput/StandardControlMap.h
    gameinput/NeutralHandoff.cpp gameinput/NeutralHandoff.h
    gameinput/NeutralHandoffRunner.cpp gameinput/NeutralHandoffRunner.h
    gameinput/IsolationCapability.cpp gameinput/IsolationCapability.h
    games/GameDetector.cpp games/GameDetector.h
    games/SteamAppLookup.cpp games/SteamAppLookup.h
    input/HotkeyManager.cpp input/HotkeyManager.h
    input/Gamepad.h
    input/HeldControlTracker.h
    input/RescanCadence.h
    input/StickNav.h
    input/SonyReportLayout.h
    input/BindingRelation.cpp input/BindingRelation.h
    input/MappingPresetMaterializer.cpp input/MappingPresetMaterializer.h
    input/MappingAssignmentResolver.cpp input/MappingAssignmentResolver.h
    input/MappingPresetModel.cpp input/MappingPresetModel.h
    input/GameSessionPresetBinder.cpp input/GameSessionPresetBinder.h
    input/BindingRuntime.cpp input/BindingRuntime.h
    input/InputPatternRecognizer.cpp input/InputPatternRecognizer.h
    input/GestureTiming.cpp input/GestureTiming.h
    input/BindingEditorModel.cpp input/BindingEditorModel.h
    input/BindingEditorModel_Persistence.cpp input/BindingEditorModel_AssignmentEditor.cpp
    input/BindingEditorModelInternal.h
    input/SteamInputAdvice.cpp input/SteamInputAdvice.h
    input/ControllerIdentity.cpp input/ControllerIdentity.h
    input/PhysicalControllerRegistry.cpp input/PhysicalControllerRegistry.h
    input/CapabilityEventRouter.cpp input/CapabilityEventRouter.h
    input/ProviderIntegration.cpp input/ProviderIntegration.h
      input/SelectiveRawHidFallback.cpp input/SelectiveRawHidFallback.h
      input/RawHidBindingCatalog.cpp input/RawHidBindingCatalog.h
      input/StoredControllerBindings.cpp input/StoredControllerBindings.h
    input/InputRateMonitor.cpp input/InputRateMonitor.h
    input/RawInputApi.cpp input/RawInputApi.h
    input/DualSenseDevice.cpp input/DualSenseDevice.h
    input/DualSenseDevice_RawInputWindow.cpp input/DualSenseDevice_SourceArbitration.cpp
    input/DualSenseDevice_ReportDecoding.cpp input/DualSenseDeviceInternal.h
    input/SupportedPads.h input/SonyCompatibility.h
    input/SonyHidReader.cpp input/SonyHidReader.h
    input/SonyReportQueue.cpp input/SonyReportQueue.h
    input/HidCloakMonitor.cpp input/HidCloakMonitor.h
    input/ButtonEdges.h
    input/XInputDevice.cpp input/XInputDevice.h
    input/HidJoystick.cpp input/HidJoystick.h
    input/WinMMDevice.cpp input/WinMMDevice.h
    integration/IntegrationMessage.h
    integration/IntegrationProtocol.cpp integration/IntegrationProtocol.h
    integration/LocalPeer.cpp integration/LocalPeer.h
    integration/BoundedFrameReader.h
    integration/LocalIntegrationServer.cpp integration/LocalIntegrationServer.h
    integration/ExternalGameContext.cpp integration/ExternalGameContext.h
    integration/IntegrationService.cpp integration/IntegrationService.h
    integration/IntegrationClient.cpp integration/IntegrationClient.h
    localization/LocaleRegistry.cpp localization/LocaleRegistry.h
    localization/LanguageManager.cpp localization/LanguageManager.h
    localization/LanguagePreference.cpp localization/LanguagePreference.h
    localization/NativeText.h
    localization/StartupLocalization.cpp localization/StartupLocalization.h
    input/MouseHookDevice.cpp input/MouseHookDevice.h
    input/MouseMonitorPolicy.h
    input/PerfTrace.cpp input/PerfTrace.h
    input/EventLoopStallMonitor.cpp input/EventLoopStallMonitor.h
    input/InputEngine.cpp input/InputEngine.h
    input/InputEngine_Arbitration.cpp input/InputEngine_HidHide.cpp
    input/InputEngine_Mapping.cpp input/InputEngine_Wiring.cpp
    input/InputEngine_Providers.cpp input/InputEngine_Actions.cpp
    input/InputEngine_KeyboardMouse.cpp input/InputEngine_Diagnostics.cpp
    input/InputEngine_Internal.h
    input/NavRepeater.cpp input/NavRepeater.h
    notify/NotificationCenter.cpp notify/NotificationCenter.h
    notify/ToastModel.cpp notify/ToastModel.h
    overlay/ForegroundAcquirer.cpp overlay/ForegroundAcquirer.h
    overlay/ForegroundApi.cpp overlay/ForegroundApi.h
    overlay/OverlayFocusTrace.cpp overlay/OverlayFocusTrace.h
    overlay/OverlayLifetimePolicy.cpp overlay/OverlayLifetimePolicy.h
    overlay/OverlayManager.cpp overlay/OverlayManager.h overlay/OverlayManagerInternal.h
    overlay/OverlayManager_Close.cpp overlay/OverlayManager_ExternalApp.cpp
    overlay/OverlayManager_GameWindow.cpp overlay/OverlayManager_Probe.cpp
    overlay/OverlayPresenter.cpp overlay/OverlayPresenter.h
    sound/SoundEngine.cpp  sound/SoundEngine.h
    sound/SoundLevels.cpp  sound/SoundLevels.h
    sound/SoundLoadTracker.cpp  sound/SoundLoadTracker.h
    share/TelegramWiring.cpp share/TelegramWiring.h
    share/providers/DesktopHandoffProvider.cpp share/providers/DesktopHandoffProvider.h
    share/providers/TelegramDesktopProvider.cpp share/providers/TelegramDesktopProvider.h
    share/providers/TelegramIntegratedProvider.cpp share/providers/TelegramIntegratedProvider.h
    share/providers/ClipboardShareProvider.cpp share/providers/ClipboardShareProvider.h
    share/providers/DiscordDesktopProvider.cpp share/providers/DiscordDesktopProvider.h
    share/providers/DiscordWebhookProvider.cpp share/providers/DiscordWebhookProvider.h
    share/providers/DiscordWebhookStore.cpp share/providers/DiscordWebhookStore.h
    share/external/ExternalProviderProtocol.cpp share/external/ExternalProviderProtocol.h
    share/external/ExternalProvider.cpp share/external/ExternalProvider.h
    share/external/ExternalProviderHost.cpp share/external/ExternalProviderHost.h
    share/providers/DiscordWebhookUpload.cpp share/providers/DiscordWebhookUpload.h
    telegram/TdRuntime.cpp telegram/TdRuntime.h telegram/TdRuntimePin.h
    telegram/TdTransport.h telegram/TdJsonTransport.cpp telegram/TdJsonTransport.h
    telegram/TelegramAccount.cpp telegram/TelegramAccount.h
    storage/CaptureFolderWatcher.cpp storage/CaptureFolderWatcher.h
    storage/CaptureScanner.cpp  storage/CaptureScanner.h
    storage/PathScope.h
    storage/ImportedCaptureCleanup.cpp storage/ImportedCaptureCleanup.h
    storage/ThumbnailService.cpp storage/ThumbnailService.h
    storage/ThumbnailScheduler.cpp storage/ThumbnailScheduler.h
    storage/ThumbnailGate.h
    tray/TrayIcon.cpp      tray/TrayIcon.h
    tray/TrayIconRenderer.cpp tray/TrayIconRenderer.h
    tray/TrayStatus.cpp    tray/TrayStatus.h
    ui/AppController.cpp   ui/AppController.h
    ui/AppController_Navigation.cpp
    ui/HdrStatusMonitor.cpp ui/HdrStatusMonitor.h
    ui/ReleaseNotesProvider.cpp ui/ReleaseNotesProvider.h
    ui/WindowPlacementController.cpp ui/WindowPlacementController.h
    ui/AppController_Profile.cpp ui/AppController_Settings.cpp
    ui/NavigationState.cpp ui/NavigationState.h
    ui/NavigationCursor.cpp ui/NavigationCursor.h
    ui/WindowChrome.cpp ui/WindowChrome.h
    ui/CaptureLibraryService.cpp ui/CaptureLibraryService.h
    ui/SettingsRouter.cpp ui/SettingsRouter.h
    ui/CurrentGameService.cpp ui/CurrentGameService.h
    ui/SteamInputHelper.cpp ui/SteamInputHelper.h
    ui/GalleryModel.cpp    ui/GalleryModel.h
    ui/ShellActions.cpp    ui/ShellActions.h
    updates/VersionNumber.cpp updates/VersionNumber.h
    updates/ReleaseInfo.h
    updates/UpdateDownloader.cpp updates/UpdateDownloader.h
    updates/UpdatePreflight.cpp updates/UpdatePreflight.h
    updates/UpdateInstaller.cpp updates/UpdateInstaller.h
    updates/GitHubReleaseSource.cpp updates/GitHubReleaseSource.h
    updates/ReleaseCatalog.cpp updates/ReleaseCatalog.h
    updates/UpdateSchedule.cpp updates/UpdateSchedule.h
    updates/RemoteReleaseNotes.cpp updates/RemoteReleaseNotes.h
    updates/UpdateService.cpp updates/UpdateService.h
    # Win32 resource: embeds the multi-size app icon into GameHQ.exe.
    ${CMAKE_SOURCE_DIR}/assets/icons/gamehq.rc
)

set_source_files_properties(ui/qml/Theme.qml ui/qml/Brand.qml PROPERTIES
    QT_QML_SINGLETON_TYPE TRUE
)

qt_add_qml_module(GameHQ
    URI GameHQ
    VERSION 1.0
    QML_FILES
        ui/qml/Main.qml
        ui/qml/OverlayWindow.qml
        ui/qml/ToastWindow.qml
        ui/qml/SettingsView.qml
        ui/qml/HelpView.qml
        ui/qml/components/ScaledSurface.qml
        ui/qml/Theme.qml
        ui/qml/Brand.qml
        ui/qml/helpers/DesktopGalleryZoom.js
        ui/qml/helpers/SidebarCategories.js
        ui/qml/helpers/PadNav.js
        ui/qml/helpers/RowLabel.js
        ui/qml/helpers/UpdateUi.js
        ui/qml/themes/Skin.qml
        ui/qml/themes/DarkSkin.qml
        ui/qml/themes/LightSkin.qml
        ui/qml/themes/HighContrastSkin.qml
        ui/qml/themes/MidnightSkin.qml
        ui/qml/themes/EmeraldSkin.qml
        ui/qml/themes/HarborSkin.qml
        ui/qml/themes/CarbonSkin.qml
        ui/qml/themes/CobaltSkin.qml
        ui/qml/themes/SynthwaveSkin.qml
        ui/qml/themes/NordSkin.qml
        ui/qml/themes/DraculaSkin.qml
        ui/qml/themes/GruvboxSkin.qml
        ui/qml/themes/ObsidianSkin.qml
        ui/qml/components/ThemeBackdrop.qml
        ui/qml/components/BulkSelection.qml
        ui/qml/components/SidebarItem.qml
        ui/qml/components/SidebarRows.qml
        ui/qml/components/SidebarGameList.qml
        ui/qml/components/SidebarModeButton.qml
        ui/qml/components/SidebarResizeHandle.qml
        ui/qml/components/PinGlyph.qml
        ui/qml/components/VersionPill.qml
        ui/qml/components/WindowControls.qml
        ui/qml/components/WindowHeader.qml
        ui/qml/components/WindowStylePicker.qml
        ui/qml/components/DesktopSidebar.qml
        ui/qml/components/DesktopGalleryHeader.qml
        ui/qml/components/DesktopGalleryFooter.qml
        ui/qml/components/DesktopGalleryGrid.qml
        ui/qml/components/DesktopPadRouter.qml
        ui/qml/components/DesktopEmptyState.qml
        ui/qml/components/OverlaySidebar.qml
        ui/qml/components/OverlayCaptureStrip.qml
        ui/qml/components/OverlayLayoutPanel.qml
        ui/qml/components/InternalOverlayPanelHost.qml
        ui/qml/components/OverlayPreview.qml
        ui/qml/components/OverlayFooter.qml
        ui/qml/components/OverlayViewer.qml
        ui/qml/components/ViewerCursor.qml
        ui/qml/components/OverlayActionMenu.qml
        ui/qml/components/CaptureTile.qml
        ui/qml/components/AccentButton.qml
        ui/qml/components/AppScrollBar.qml
        ui/qml/components/TileIconButton.qml
        ui/qml/components/VideoBadge.qml
        ui/qml/components/BindingCard.qml
        ui/qml/components/BindingSegmentedControl.qml
        ui/qml/components/BindingAssignmentDialog.qml
        ui/qml/components/BindingConflictDialog.qml
        ui/qml/components/BindingCompatibilityDialog.qml
        ui/qml/components/TabFence.qml
        ui/qml/components/DialogShell.qml
        ui/qml/components/DialogPromptText.qml
        ui/qml/components/ConfirmDialog.qml
        ui/qml/components/ShareDialog.qml
        ui/qml/components/MappingPresetNameDialog.qml
        ui/qml/components/MappingPresetDeleteDialog.qml
        ui/qml/components/MappingPresetActionsDialog.qml
        ui/qml/components/Toast.qml
        ui/qml/components/UpdateBanner.qml
        ui/qml/components/UpdateProgressBar.qml
        ui/qml/components/ControllerWarningBanner.qml
        ui/qml/components/AboutWhatsNewDialog.qml
        ui/qml/components/AboutProductHeader.qml
        ui/qml/components/HelpDialog.qml
        ui/qml/components/DialogCloseButton.qml
        ui/qml/components/TextLink.qml
        ui/qml/components/Lightbox.qml
        ui/qml/components/MediaStage.qml
        ui/qml/components/PlayerControls.qml
        ui/qml/components/BetaUpdatesRow.qml
        ui/qml/components/SettingsCombo.qml
        ui/qml/components/SettingsPage.qml
        ui/qml/components/SettingsPageHeader.qml
        ui/qml/components/SettingsSection.qml
        ui/qml/components/SettingsRow.qml
        ui/qml/components/SettingsToggle.qml
        ui/qml/components/SettingsSlider.qml
        ui/qml/components/SettingsCategoryButton.qml
        ui/qml/components/SettingsSegmentedControl.qml
        ui/qml/components/SettingsPathRow.qml
        ui/qml/components/SettingsLinkRow.qml
        ui/qml/components/SettingsStatusStrip.qml
        ui/qml/components/SettingsActionTile.qml
        ui/qml/components/ShareDestinationsSection.qml
        ui/qml/components/SettingsEmptyState.qml
        ui/qml/components/SettingsDisclosure.qml
        ui/qml/settings/GeneralSettingsPage.qml
        ui/qml/settings/CaptureSettingsPage.qml
        ui/qml/settings/SharingSettingsPage.qml
        ui/qml/settings/TelegramAccountSection.qml
        ui/qml/settings/ReplaySettingsPage.qml
        ui/qml/settings/InputSettingsPage.qml
        ui/qml/settings/InputGestureTimingSection.qml
        ui/qml/settings/MappingPresetSection.qml
        ui/qml/settings/LibrarySettingsPage.qml
        ui/qml/settings/FeedbackSettingsPage.qml
        ui/qml/settings/AdvancedSettingsPage.qml
        ui/qml/settings/AboutSettingsPage.qml
    )

# Keep catalog synchronization developer-driven through tools/i18n/sync.ps1.
# Qt's generated lupdate targets remain explicit and preserve obsolete history;
# neither path is a dependency of an ordinary app build. Normal builds only run
# lrelease for tracked TS inputs, then embed the generated QM under :/i18n.
set(gamehq_app_ts_files
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_en_US.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_zh_Hans.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_ru_RU.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_es_ES.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_pt_BR.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_de_DE.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_ja_JP.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_fr_FR.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_pl_PL.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_ko_KR.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_zh_Hant.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_tr_TR.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_th_TH.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_es_419.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_uk_UA.ts"
    "${CMAKE_SOURCE_DIR}/i18n/app/gamehq_it_IT.ts"
)
if(GAMEHQ_ENABLE_PSEUDO_LOCALES)
    list(APPEND gamehq_app_ts_files
        "${GAMEHQ_PSEUDO_I18N_DIR}/gamehq_en_XA.ts"
        "${GAMEHQ_PSEUDO_I18N_DIR}/gamehq_ar_XB.ts")
endif()
gamehq_add_id_translations(GameHQ
    TS_FILES ${gamehq_app_ts_files}
    LUPDATE_EXTRA_TARGETS gamehq_input_values)

set(gamehq_locale_manifest "${CMAKE_SOURCE_DIR}/i18n/locales.json")
if(GAMEHQ_ENABLE_PSEUDO_LOCALES)
    set(gamehq_locale_manifest "${GAMEHQ_PSEUDO_MANIFEST}")
endif()
get_filename_component(gamehq_locale_manifest_dir "${gamehq_locale_manifest}" DIRECTORY)
qt_add_resources(GameHQ "localization_manifest"
    PREFIX "/i18n"
    BASE "${gamehq_locale_manifest_dir}"
    FILES "${gamehq_locale_manifest}"
)

qt_add_resources(GameHQ "icons"
    PREFIX "/icons"
    BASE "${CMAKE_SOURCE_DIR}/assets/icons"
    FILES
        "${CMAKE_SOURCE_DIR}/assets/icons/gamehq.svg"
        "${CMAKE_SOURCE_DIR}/assets/icons/gamehq.ico"
)

qt_add_resources(GameHQ "cursors"
    PREFIX "/cursors"
    BASE "${CMAKE_SOURCE_DIR}/assets/cursors"
    FILES
        "${CMAKE_SOURCE_DIR}/assets/cursors/grab.cur"
        "${CMAKE_SOURCE_DIR}/assets/cursors/grabbing.cur"
)

qt_add_resources(GameHQ "sounds"
    PREFIX "/sounds"
    BASE "${CMAKE_SOURCE_DIR}/assets/sounds"
    FILES
        "${CMAKE_SOURCE_DIR}/assets/sounds/boosted/nav_tick.wav"
        "${CMAKE_SOURCE_DIR}/assets/sounds/boosted/overlay_open.wav"
        "${CMAKE_SOURCE_DIR}/assets/sounds/boosted/overlay_close.wav"
        "${CMAKE_SOURCE_DIR}/assets/sounds/boosted/favorite.wav"
        "${CMAKE_SOURCE_DIR}/assets/sounds/boosted/confirm.wav"
        "${CMAKE_SOURCE_DIR}/assets/sounds/boosted/error.wav"
        "${CMAKE_SOURCE_DIR}/assets/sounds/boosted/screenshot.wav"
        "${CMAKE_SOURCE_DIR}/assets/sounds/boosted/replay_saved.wav"
        "${CMAKE_SOURCE_DIR}/assets/sounds/boosted/capture_accepted.wav"
)

set(GAMEHQ_LOCALIZED_RELEASE_NOTES
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.index.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.de-DE.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.en-US.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.es-419.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.es-ES.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.fr-FR.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.it-IT.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.ja-JP.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.ko-KR.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.pl-PL.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.pt-BR.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.ru-RU.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.th-TH.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.tr-TR.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.uk-UA.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.zh-Hans.json"
    "${CMAKE_SOURCE_DIR}/assets/release-notes/generated/release-notes.zh-Hant.json")
qt_add_resources(GameHQ "localized_release_notes"
    PREFIX "/release-notes/generated"
    BASE "${CMAKE_SOURCE_DIR}/assets/release-notes/generated"
    FILES ${GAMEHQ_LOCALIZED_RELEASE_NOTES}
)

target_include_directories(GameHQ PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_BINARY_DIR}/generated
    ${CMAKE_SOURCE_DIR}/third_party/gameinput/include
)

set_property(SOURCE overlay/OverlayManager.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS GAMEHQ_INTERNAL_OVERLAY_PANELS=$<BOOL:${GAMEHQ_INTERNAL_OVERLAY_PANELS}>)

target_compile_definitions(GameHQ PRIVATE
    GAMEHQ_VERSION="${GAMEHQ_VERSION_FULL}"
    GAMEHQ_PRERELEASE="${GAMEHQ_PRERELEASE}"
    GAMEHQ_TELEGRAM_INTEGRATED_BUILD=$<BOOL:${GAMEHQ_TELEGRAM_INTEGRATED}>
    UNICODE _UNICODE
)

target_link_libraries(GameHQ PRIVATE
    gamehq_game_identity
    gamehq_input_values
    gamehq_paths
    gamehq_config
    gamehq_input_diagnostics
    gamehq_storage
    gamehq_input_bindings
    gamehq_replay_export
    gamehq_share
    gamehq_release_trust
    Qt6::Core Qt6::Gui Qt6::Quick Qt6::Sql Qt6::Widgets Qt6::Svg
    Qt6::Multimedia Qt6::Network
    # `hid` backs the selective Raw HID fallback's report parsing
    # (RIDI_PREPARSEDDATA + HidP_GetUsages in RawInputApi.cpp).
    user32 gdi32 version cfgmgr32 hid dwmapi
    # GetDpiForMonitor: Windows' current scale per monitor (NativeDisplays.h).
    shcore
    # 0.5 Windows Graphics Capture frame pump (WinRT raw-ABI path, no cppwinrt).
    windowsapp runtimeobject ole32 oleaut32 d3d11 dxgi dxguid uuid
    # t24 experimental HDR tone-map shader (runtime HLSL compile via D3DCompile).
    d3dcompiler
    # 0.5 Step 4 H.264 encode via Media Foundation SinkWriter (fragmented MP4).
    mfplat mfreadwrite mfuuid mf avrt ksuser mmdevapi
    # Share Platform secrets in the Windows Credential Manager (ShareSecurity);
    # shell32 parses the Telegram `tg` handler command line.
    advapi32 shell32
)

set_target_properties(GameHQ PROPERTIES
    WIN32_EXECUTABLE TRUE
)

# Tiny static Win32 launcher for clean package roots (docs/packaging.md).
# The packaging scripts copy it to build/GameHQ.exe or dist/GameHQ/GameHQ.exe;
# the real executable and every runtime dependency live below app/.
add_executable(GameHQLauncher WIN32
    launcher/LauncherMain.cpp
    launcher/LauncherCommandLine.cpp launcher/LauncherCommandLine.h
    launcher/LauncherLocalization.cpp launcher/LauncherLocalization.h
    launcher/LauncherResources.h launcher/LauncherStrings.rc
    launcher/UpdaterPromotion.cpp launcher/UpdaterPromotion.h
    core/UpdateMaintenance.cpp core/UpdateMaintenance.h
    ${CMAKE_SOURCE_DIR}/assets/icons/gamehq.rc
)
target_include_directories(GameHQLauncher PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_options(GameHQLauncher PRIVATE -static)

# Static updater helper: it must remain runnable while app/ and Qt DLLs are
# being replaced. Stage 1 exposes only a transaction-safe --dry-run mode.
set(GAMEHQ_UPDATER_SOURCES
    updater/UpdaterMain.cpp
    updater/UpdaterTransaction.cpp updater/UpdaterTransaction.h
    updater/UpdaterStaging.cpp updater/UpdaterStaging.h
    updater/UpdaterDataSnapshot.cpp updater/UpdaterDataSnapshot.h
    updater/UpdaterSwap.cpp updater/UpdaterSwap.h
    updater/UpdaterHealth.cpp updater/UpdaterHealth.h
    updater/UpdaterRecovery.cpp updater/UpdaterRecovery.h
    core/UpdateMaintenance.cpp core/UpdateMaintenance.h
    core/UpdaterHandshake.cpp core/UpdaterHandshake.h
)
add_executable(GameHQUpdater ${GAMEHQ_UPDATER_SOURCES})
target_include_directories(GameHQUpdater PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(GameHQUpdater PRIVATE miniz bcrypt shell32 ole32)
target_link_libraries(GameHQUpdater PRIVATE gamehq_release_trust)
target_link_options(GameHQUpdater PRIVATE -static -municode)
target_compile_definitions(GameHQUpdater PRIVATE
    GAMEHQ_UPDATER_VERSION="${GAMEHQ_VERSION_FULL}")

# TEST ONLY twin of the helper above. Same sources, same flags; the only
# difference is that it links the trust library built with the public RFC 8032
# vector key, so tests/tst_updatertransaction.cpp can drive a real updater
# process over a synthetic signed release while the shipped GameHQUpdater keeps
# production-only trust. Nothing packages it: packaging copies GameHQUpdater.exe
# by name, and the shipped helper is asserted to reject this material.
if(GAMEHQ_BUILD_TESTS)
    gamehq_add_release_trust_library(gamehq_release_trust_testkeys ON)
    add_executable(updater_test_trust_fixture ${GAMEHQ_UPDATER_SOURCES})
    target_include_directories(updater_test_trust_fixture PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(updater_test_trust_fixture PRIVATE miniz bcrypt shell32 ole32)
    target_link_libraries(updater_test_trust_fixture PRIVATE gamehq_release_trust_testkeys)
    target_link_options(updater_test_trust_fixture PRIVATE -static -municode)
    target_compile_definitions(updater_test_trust_fixture PRIVATE
        GAMEHQ_UPDATER_VERSION="${GAMEHQ_VERSION_FULL}")
endif()

# Minimal GameInput runtime probe (Phase 5 t17, docs/design/gameinput-spike.md).
# Links the vendored MIT loader from the Microsoft.GameInput package and proves
# app-local side-by-side resolution plus clean fail-soft when the runtime is
# absent. Never shipped as a startup dependency.
add_executable(GameInputRuntimeProbe
    gameinput/GameInputRuntimeProbe.cpp
    ${CMAKE_SOURCE_DIR}/third_party/gameinput/src/GameInput.cpp
)
target_include_directories(GameInputRuntimeProbe PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/third_party/gameinput/include)
target_compile_definitions(GameInputRuntimeProbe PRIVATE UNICODE _UNICODE)
target_link_options(GameInputRuntimeProbe PRIVATE -static)

# The vendored GameInput loader is upstream code compiled into the probe; keep
# its diagnostics silent instead of patching third_party/.
set_source_files_properties(
    ${CMAKE_SOURCE_DIR}/third_party/gameinput/src/GameInput.cpp
    PROPERTIES COMPILE_OPTIONS "-w")
foreach(gamehq_warning_target GameHQ GameHQLauncher GameHQUpdater GameInputRuntimeProbe)
    gamehq_enable_warnings(${gamehq_warning_target})
endforeach()
if(GAMEHQ_BUILD_TESTS)
    gamehq_enable_warnings(updater_test_trust_fixture)
endif()

# Keep this channel choice private to the shipped application, not test fixtures.
target_compile_definitions(GameHQ PRIVATE
    GAMEHQ_SONY_HID_READER_DEFAULT=$<BOOL:${GAMEHQ_SONY_HID_READER_DEFAULT}>)
