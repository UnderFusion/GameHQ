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
gamehq_enable_warnings(media_session_broker_probe)

gamehq_add_test(tst_capturepublisher
    tst_capturepublisher.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/CapturePublisher.cpp")

# Recorder restore/trim and export-task lifetime with file fixtures, plus
# partial-segment encoding/remux with synthetic video and audio, plus bounded
# desktop and game-audio WASAPI initialization checks (no window or playback).
# aud3-f7: crafted fMP4 metadata and a stalled sample reader fail safely.
gamehq_add_test(tst_replayexporthardening
    tst_replayexporthardening.cpp)
target_link_libraries(tst_replayexporthardening PRIVATE
    gamehq_replay_export
    Qt6::Gui ole32 mfplat mfreadwrite mfuuid mf)

gamehq_add_test(tst_segmentrecorder
    tst_segmentrecorder.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/AudioCapture.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/AudioEndpointWatcher.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/AudioSourcePolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentRecorder.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentTimeline.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentRing.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/GpuFrameReader.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SinkWriterVideo.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReusedEncoderVideo.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/HwH264Encoder.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentLease.cpp")
target_link_libraries(tst_segmentrecorder PRIVATE
    gamehq_replay_export
    Qt6::Gui d3d11 dxguid ole32 oleaut32 mfplat mfreadwrite mfuuid uuid ksuser mmdevapi)
# Only generated media. The full suite also opens real audio endpoints.
add_test(NAME tst_segmentrecorder_synthetic COMMAND tst_segmentrecorder
    silentStretchKeepsAudioContinuousAndInSync captureGapKeepsTheVideoTimeline
    reusedEncoderWritesIndependentSegments exportRecoversSamplesMediaFoundationSkips
    -o -,txt -o "${GAMEHQ_QT_TEST_REPORT_DIR}/tst_segmentrecorder_synthetic.xml,junitxml")
gamehq_set_qt_test_defaults(tst_segmentrecorder_synthetic)

# Separate tone-playing process for the opt-in game-audio test: process
# loopback must capture it on any output device and nothing else.
add_executable(audio_tone_fixture audio_tone_fixture.cpp)
target_link_options(audio_tone_fixture PRIVATE -static -municode)
target_link_libraries(audio_tone_fixture PRIVATE ole32 uuid ksuser)
set_target_properties(audio_tone_fixture PROPERTIES WIN32_EXECUTABLE FALSE)
gamehq_enable_warnings(audio_tone_fixture)
target_compile_definitions(tst_segmentrecorder PRIVATE
    AUDIO_TONE_FIXTURE="$<TARGET_FILE:audio_tone_fixture>")
add_dependencies(tst_segmentrecorder audio_tone_fixture)

# The recorder's timeline, footage ring and video backends without a recorder.
gamehq_add_test(tst_segmentparts
    tst_segmentparts.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentTimeline.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentRing.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/GpuFrameReader.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SinkWriterVideo.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReusedEncoderVideo.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/HwH264Encoder.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentLease.cpp")
target_link_libraries(tst_segmentparts PRIVATE
    gamehq_replay_export
    Qt6::Gui d3d11 dxguid ole32 oleaut32 mfplat mfreadwrite mfuuid uuid)

gamehq_add_test(tst_framepumpservice
    tst_framepumpservice.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/AudioSourcePolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayBufferState.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayBufferState.h")

# Capture-border verdict (p4-2): pure derivation, no WinRT and no capture device.
gamehq_add_test(tst_captureborderstate
    tst_captureborderstate.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/CaptureBorderState.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/CaptureBorderState.h")
target_link_libraries(tst_captureborderstate PRIVATE gamehq_config)

# p1-2: the identity that ties one capture press to its outcome in the log.
gamehq_add_test(tst_capturerequest
    tst_capturerequest.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/CaptureRequest.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/CaptureRequest.h")

gamehq_add_test(tst_hdrtonemap
    tst_hdrtonemap.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/hdr/HdrToneMapMath.cpp")

gamehq_add_test(tst_hdrcapabilities
    tst_hdrcapabilities.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/HdrCapabilities.cpp")
target_link_libraries(tst_hdrcapabilities PRIVATE
    user32 dxgi ole32 mfplat mfuuid mf)

# HDR status behind the Advanced page, with replaced probes (no driver calls).
gamehq_add_test(tst_hdrstatusmonitor
    tst_hdrstatusmonitor.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/HdrStatusMonitor.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/HdrCapabilities.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/PerfTrace.cpp")
target_link_libraries(tst_hdrstatusmonitor PRIVATE
    gamehq_config
    user32 dxgi ole32 mfplat mfuuid mf)

# GPU smoke test (t24): needs a real D3D11 device, so it is not "pure logic"
# like the tests above — it self-skips via QSKIP when no D3D11 hardware
# device or no FP16 support is available (see the test file header comment).
gamehq_add_test(tst_hdrgputonemap
    tst_hdrgputonemap.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/hdr/HdrToneMapMath.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/hdr/GpuToneMapper.cpp")
target_link_libraries(tst_hdrgputonemap PRIVATE d3d11 d3dcompiler)

# t37/A07: SDR screenshot readback against an off-screen pattern DC.
gamehq_add_test(tst_gdireadback
    tst_gdireadback.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/GdiReadback.cpp")
target_link_libraries(tst_gdireadback PRIVATE Qt6::Gui gdi32 user32)

# Real service entry points, deterministic update gate, no capture hardware.
gamehq_add_test(tst_captureacknowledgement
    tst_captureacknowledgement.cpp
    "${CMAKE_SOURCE_DIR}/src/capture/FramePumpService.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/CaptureTargetSelector.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/FramePumpPipeline.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReplayCache.cpp"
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
    "${CMAKE_SOURCE_DIR}/src/capture/AudioEndpointWatcher.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/AudioSourcePolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentRecorder.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentTimeline.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentRing.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/GpuFrameReader.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SinkWriterVideo.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/ReusedEncoderVideo.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/HwH264Encoder.cpp"
    "${CMAKE_SOURCE_DIR}/src/capture/SegmentLease.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/CaptureLocations.cpp"
    "${CMAKE_SOURCE_DIR}/src/games/GameDetector.cpp"
    "${CMAKE_SOURCE_DIR}/src/core/ProcessIdentity.cpp"
    "${CMAKE_SOURCE_DIR}/src/games/SteamAppLookup.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/ExternalGameContext.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp"
)
target_link_libraries(tst_captureacknowledgement PRIVATE gamehq_config gamehq_replay_export gamehq_paths)
target_compile_definitions(tst_captureacknowledgement PRIVATE UNICODE _UNICODE)
target_link_libraries(tst_captureacknowledgement PRIVATE
    Qt6::Gui Qt6::Widgets Qt6::Network
    user32 gdi32 version winmm dwmapi windowsapp runtimeobject ole32 oleaut32
    d3d11 dxgi dxguid uuid d3dcompiler mfplat mfreadwrite mfuuid mf avrt ksuser mmdevapi)
# Worker startup sweeps its replay cache. Keep that cache isolated from user data.
set_target_properties(tst_captureacknowledgement PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/captureacknowledgement")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/tests/captureacknowledgement/portable.flag" CONTENT "")

# App's real capture wiring, controller and library: every outcome must reach the
# gallery, the toast and the sound. SoundEngine.h is listed for its moc only;
# the test links a recording SoundEngine instead of the real one.
get_target_property(CAPTURE_WIRING_SOURCES tst_captureacknowledgement SOURCES)
list(REMOVE_ITEM CAPTURE_WIRING_SOURCES tst_captureacknowledgement.cpp)
get_target_property(CAPTURE_WIRING_LIBRARIES tst_captureacknowledgement LINK_LIBRARIES)
gamehq_add_test(tst_capturewiring
    tst_capturewiring.cpp
    ${CAPTURE_WIRING_SOURCES}
    "${CMAKE_SOURCE_DIR}/src/app/App_CaptureWiring.cpp"
    "${CMAKE_SOURCE_DIR}/src/app/CaptureWiring.h"
    "${CMAKE_SOURCE_DIR}/src/config/PortableProfileDestination.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/PortableProfileImporter.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/SettingsApplyPolicy.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/StartupManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/core/WindowPlacement.cpp"
    "${CMAKE_SOURCE_DIR}/src/diagnostics/Logger.cpp"
    "${CMAKE_SOURCE_DIR}/src/input/PerfTrace.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LanguageManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/localization/LocaleRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/notify/NotificationCenter.cpp"
    "${CMAKE_SOURCE_DIR}/src/notify/ToastModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/sound/SoundEngine.h"
    "${CMAKE_SOURCE_DIR}/src/sound/SoundLevels.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureFolderWatcher.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureScanner.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ImportedCaptureCleanup.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/AppController.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/HdrStatusMonitor.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/ReleaseNotesProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/AppController_Navigation.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/AppController_Profile.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/AppController_Settings.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/CaptureLibraryService.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/CurrentGameService.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/GalleryModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/NavigationState.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/SettingsRouter.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/ShellActions.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/WindowPlacementController.cpp"
    "${CMAKE_SOURCE_DIR}/src/updates/ReleaseNotes.cpp")
target_link_libraries(tst_capturewiring PRIVATE
    gamehq_input_diagnostics gamehq_storage
    ${CAPTURE_WIRING_LIBRARIES}
    gamehq_game_identity gamehq_input_values gamehq_release_trust
    Qt6::Quick Qt6::Multimedia Qt6::Sql shcore advapi32 shell32)
target_compile_definitions(tst_capturewiring PRIVATE
    UNICODE _UNICODE GAMEHQ_VERSION="${GAMEHQ_VERSION_FULL}")
# Portable, like tst_captureacknowledgement: replay cache and thumbnails stay
# next to the test exe.
set_target_properties(tst_capturewiring PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/capturewiring")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/tests/capturewiring/portable.flag" CONTENT "")
set_tests_properties(tst_capturewiring PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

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
