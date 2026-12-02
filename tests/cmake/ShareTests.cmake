# Share Platform core (t9): provider contract, target/job/result rules.
gamehq_add_test(tst_sharecore
    tst_sharecore.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/security/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp")
target_link_libraries(tst_sharecore PRIVATE advapi32)

# Share Platform UI (t10): the real ShareDialog.qml driven by pad calls.
gamehq_add_test(tst_sharedialog
    tst_sharedialog.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/security/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp")
target_link_libraries(tst_sharedialog PRIVATE Qt6::Gui Qt6::Qml Qt6::Quick advapi32)
target_compile_definitions(tst_sharedialog PRIVATE
    GAMEHQ_QML_SOURCE_DIR="${CMAKE_SOURCE_DIR}/src"
    GAMEHQ_QML_IMPORT_DIR="${CMAKE_BINARY_DIR}/src")
add_dependencies(tst_sharedialog GameHQ)

# Share Platform security (t11): redaction, Credential Manager store, session dirs.
gamehq_add_test(tst_sharesecurity
    tst_sharesecurity.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/security/ShareSecurity.cpp")
target_link_libraries(tst_sharesecurity PRIVATE advapi32)

# Telegram Desktop hand-off provider (t12): handler parsing, exact file, never "sent".
gamehq_add_test(tst_sharetelegramdesktop
    tst_sharetelegramdesktop.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/security/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/TelegramDesktopProvider.cpp")
target_link_libraries(tst_sharetelegramdesktop PRIVATE advapi32 shell32 user32)

# Discord Desktop hand-off provider (t14): clipboard + open, never "sent".
gamehq_add_test(tst_sharediscorddesktop
    tst_sharediscorddesktop.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/security/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordDesktopProvider.cpp")
target_link_libraries(tst_sharediscorddesktop PRIVATE advapi32 shell32 user32)

# Discord channel (webhook) provider (t17): multipart upload, sent only from the
# response, failure/rate-limit/revoked codes, secrets out of files and logs.
gamehq_add_test(tst_sharediscordwebhook
    tst_sharediscordwebhook.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/security/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordWebhookStore.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordWebhookUpload.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordWebhookProvider.cpp")
target_link_libraries(tst_sharediscordwebhook PRIVATE Qt6::Network advapi32)

# Share Provider API v1 (t18): handshake/version/capability negotiation, hostile
# input, target and job lifecycle, file-access boundary, disconnect and timeout.
gamehq_add_test(tst_shareexternalprovider
    tst_shareexternalprovider.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/security/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/external/ExternalProviderProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/external/ExternalProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalPeer.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/external/ExternalProviderHost.cpp")
target_link_libraries(tst_shareexternalprovider PRIVATE Qt6::Network advapi32)

# Share Provider API v1 conformance (t19): launches the sample provider as a
# separate process and talks to the real host over the real pipe. Skips itself
# when no Python 3 is installed (GAMEHQ_SHARE_PYTHON selects the interpreter).
gamehq_add_test(tst_shareexternalconformance
    tst_shareexternalconformance.cpp
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/security/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/external/ExternalProviderProtocol.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/external/ExternalProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/integration/LocalPeer.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/external/ExternalProviderHost.cpp")
target_link_libraries(tst_shareexternalconformance PRIVATE Qt6::Network advapi32)
target_compile_definitions(tst_shareexternalconformance PRIVATE
    GAMEHQ_SHARE_SAMPLE_PATH="${CMAKE_SOURCE_DIR}/integrations/share-provider/sample_provider.py")

# Telegram Integrated runtime loader (t22). The fake DLLs stand in for
# tdjson.dll and are placed next to the test exe, so the loader is exercised
# against real LoadLibrary behaviour without shipping any TDLib code.
foreach(_variant IN ITEMS ok oldver partial)
    add_library(fake_tdjson_${_variant} SHARED fake_tdjson.cpp)
    set_target_properties(fake_tdjson_${_variant} PROPERTIES PREFIX "")
    target_link_options(fake_tdjson_${_variant} PRIVATE -static)
    gamehq_enable_warnings(fake_tdjson_${_variant})
endforeach()
target_compile_definitions(fake_tdjson_oldver PRIVATE FAKE_TD_VERSION="1.0.0")
target_compile_definitions(fake_tdjson_partial PRIVATE FAKE_TD_OMIT_SEND)
gamehq_add_test(tst_tdruntime
    tst_tdruntime.cpp
    "${CMAKE_SOURCE_DIR}/src/telegram/TdRuntime.cpp")
add_dependencies(tst_tdruntime fake_tdjson_ok fake_tdjson_oldver fake_tdjson_partial)

# TDLib receive-thread ownership: a late td_receive must not outlive stop()
# unsafely (aud-b9).
gamehq_add_test(tst_tdjsontransport
    tst_tdjsontransport.cpp
    "${CMAKE_SOURCE_DIR}/src/telegram/TdTransport.h"
    "${CMAKE_SOURCE_DIR}/src/telegram/TdJsonTransport.cpp")

# Telegram Integrated auth/session lifecycle (t23) against a scripted TDLib.
gamehq_add_test(tst_telegramaccount
    tst_telegramaccount.cpp
    FakeTdTransport.h
    "${CMAKE_SOURCE_DIR}/src/telegram/TdTransport.h"
    "${CMAKE_SOURCE_DIR}/src/telegram/TelegramAccount.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/security/ShareSecurity.cpp")
target_link_libraries(tst_telegramaccount PRIVATE advapi32)
set_tests_properties(tst_telegramaccount PROPERTIES TIMEOUT 180)

# Telegram Integrated targets and sending (t24) against a scripted TDLib.
gamehq_add_test(tst_telegramprovider
    tst_telegramprovider.cpp
    FakeTdTransport.h
    "${CMAKE_SOURCE_DIR}/src/telegram/TdTransport.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/telegram/TdRuntime.cpp"
    "${CMAKE_SOURCE_DIR}/src/telegram/TelegramAccount.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/security/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/TelegramIntegratedProvider.cpp")
target_link_libraries(tst_telegramprovider PRIVATE advapi32)
set_tests_properties(tst_telegramprovider PROPERTIES TIMEOUT 180)

# Telegram Integrated must not be reachable from a standard build (t25): the
# wiring helper is compiled exactly as in the app, with the same gate.
gamehq_add_test(tst_telegramgate
    tst_telegramgate.cpp
    "${CMAKE_SOURCE_DIR}/src/share/TelegramWiring.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/TelegramDesktopProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/security/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp")
target_compile_definitions(tst_telegramgate PRIVATE
    GAMEHQ_TELEGRAM_INTEGRATED_BUILD=$<BOOL:${GAMEHQ_TELEGRAM_INTEGRATED}>)
target_link_libraries(tst_telegramgate PRIVATE advapi32 shell32 user32)

# Sharing as a first-class Settings page (t26): navigation, Capture free of
# Share controls, per-method toggles and configuration surviving disable.
gamehq_add_test(tst_sharesettings
    tst_sharesettings.cpp
    "${CMAKE_SOURCE_DIR}/src/ui/NavigationState.cpp"
    "${CMAKE_SOURCE_DIR}/src/config/ConfigManager.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareTypes.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProvider.h"
    "${CMAKE_SOURCE_DIR}/src/share/ShareProviderRegistry.cpp"
    "${CMAKE_SOURCE_DIR}/src/security/ShareSecurity.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/ShareService.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/TelegramDesktopProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordDesktopProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordWebhookProvider.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordWebhookStore.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/DiscordWebhookUpload.cpp"
    "${CMAKE_SOURCE_DIR}/src/share/providers/ClipboardShareProvider.cpp")
target_compile_definitions(tst_sharesettings PRIVATE GAMEHQ_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(tst_sharesettings PRIVATE Qt6::Gui Qt6::Network advapi32 shell32 user32)
