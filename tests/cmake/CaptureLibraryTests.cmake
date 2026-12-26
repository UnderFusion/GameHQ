gamehq_add_test(tst_gamerowrepair
    tst_gamerowrepair.cpp)
target_link_libraries(tst_gamerowrepair PRIVATE gamehq_storage)

gamehq_add_test(tst_gamemetadatabackfill
    tst_gamemetadatabackfill.cpp)
target_link_libraries(tst_gamemetadatabackfill PRIVATE gamehq_storage gamehq_paths Qt6::Sql Qt6::Gui Qt6::Widgets)

gamehq_add_test(tst_gameiconcache
    tst_gameiconcache.cpp)
target_link_libraries(tst_gameiconcache PRIVATE gamehq_storage gamehq_paths Qt6::Gui Qt6::Widgets)
# Shell icons come from the Windows platform theme; the offscreen platform a
# release run exports only has generic icons. No window is ever created.
set_tests_properties(tst_gameiconcache PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows")

gamehq_add_test(tst_captureiconrefresh
    tst_captureiconrefresh.cpp)
target_link_libraries(tst_captureiconrefresh PRIVATE
    gamehq_storage
    gamehq_input_values gamehq_paths Qt6::Sql Qt6::Gui Qt6::Widgets)

# Capture deletion: file/DB failure paths with an injected filesystem seam.
gamehq_add_test(tst_capturelibrarydeletion
    tst_capturelibrarydeletion.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/CaptureLibraryService.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.h"
    "${CMAKE_SOURCE_DIR}/src/ui/GalleryModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/ShellActions.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp")
target_link_libraries(tst_capturelibrarydeletion PRIVATE gamehq_replay_export gamehq_storage gamehq_input_values gamehq_paths)
# ThumbnailService pulls ReplayExporter in for video thumbnails, which needs
# the Media Foundation import libraries even though no test decodes a clip.
target_link_libraries(tst_capturelibrarydeletion PRIVATE
    Qt6::Sql Qt6::Gui Qt6::Widgets ole32 mfplat mfreadwrite mfuuid mf)

# Capture commit: what the library actually did with a finished capture.
gamehq_add_test(tst_capturecommitoutcome
    tst_capturecommitoutcome.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/CaptureLibraryService.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.h"
    "${CMAKE_SOURCE_DIR}/src/ui/GalleryModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/ShellActions.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp")
target_link_libraries(tst_capturecommitoutcome PRIVATE
    gamehq_replay_export gamehq_storage
    gamehq_input_values gamehq_paths
    Qt6::Sql Qt6::Gui Qt6::Widgets ole32 mfplat mfreadwrite mfuuid mf)

# t38/A08: bounded, deduplicated thumbnail jobs; commit before preview.
gamehq_add_test(tst_thumbnailscheduler
    tst_thumbnailscheduler.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/CaptureLibraryService.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.h"
    "${CMAKE_SOURCE_DIR}/src/ui/GalleryModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/ShellActions.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp")
target_link_libraries(tst_thumbnailscheduler PRIVATE
    gamehq_replay_export gamehq_storage
    gamehq_input_values gamehq_paths
    Qt6::Sql Qt6::Gui Qt6::Widgets ole32 mfplat mfreadwrite mfuuid mf)

# t39/A09: library models and queries at 1k/10k/50k rows.
gamehq_add_test(tst_galleryscale
    tst_galleryscale.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/CaptureLibraryService.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailScheduler.h"
    "${CMAKE_SOURCE_DIR}/src/ui/GalleryModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/ui/ShellActions.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp")
target_link_libraries(tst_galleryscale PRIVATE
    gamehq_replay_export gamehq_storage
    gamehq_input_values gamehq_paths
    Qt6::Sql Qt6::Gui Qt6::Widgets ole32 psapi mfplat mfreadwrite mfuuid mf)

# Library follows the disk: vanished media hidden (never deleted), restored media back.
gamehq_add_test(tst_capturefilesync
    tst_capturefilesync.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/GalleryModel.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureScanner.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ImportedCaptureCleanup.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureFolderWatcher.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp")
target_link_libraries(tst_capturefilesync PRIVATE
    gamehq_replay_export gamehq_storage
    gamehq_input_values gamehq_paths
    Qt6::Sql Qt6::Gui Qt6::Widgets ole32 mfplat mfreadwrite mfuuid mf)
set_target_properties(tst_capturefilesync PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/capturefilesync")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/tests/capturefilesync/portable.flag" CONTENT "")

# aud3-b3: how a pass finds new captures - roots and their order, media
# suffixes, game/source inference, nested roots, tombstones. Managed roots are
# stubbed in the test (CaptureLocations.h is listed for its moc only), so no
# real capture folder is ever walked.
gamehq_add_test(tst_capturescanner
    tst_capturescanner.cpp
    "${CMAKE_SOURCE_DIR}/src/config/CaptureLocations.h"
    "${CMAKE_SOURCE_DIR}/src/storage/CaptureScanner.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ImportedCaptureCleanup.cpp"
    "${CMAKE_SOURCE_DIR}/src/storage/ThumbnailService.cpp")
target_link_libraries(tst_capturescanner PRIVATE
    gamehq_replay_export gamehq_storage
    gamehq_input_values gamehq_paths
    Qt6::Sql Qt6::Gui Qt6::Widgets ole32 mfplat mfreadwrite mfuuid mf)
# Portable, like tst_replaythumbnail: Paths::dataDir() (reached through
# repairMovedPath for a watched folder that does not exist) then stays next to
# the test exe instead of adopting legacy folders in the user profile.
set_target_properties(tst_capturescanner PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/capturescanner")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/tests/capturescanner/portable.flag" CONTENT "")

gamehq_add_test(tst_capturedatabaserepair
    tst_capturedatabaserepair.cpp)
target_link_libraries(tst_capturedatabaserepair PRIVATE
    gamehq_storage
    gamehq_input_values gamehq_paths Qt6::Sql Qt6::Gui Qt6::Widgets)
# Portable, like tst_capturescanner: the moved-folder and log cases need data
# and log folders the test owns.
set_target_properties(tst_capturedatabaserepair PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/capturedatabaserepair")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/tests/capturedatabaserepair/portable.flag" CONTENT "")
