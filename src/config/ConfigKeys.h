#pragma once
#include <QLatin1StringView>

// The complete set of config.json keys (docs/settings-reference.md). ConfigManager
// stores flat, dotted keys; these constants are the single place a key is
// spelled, so a typo is a compile error instead of a silent fall back to the
// default value.
//
// Scope: C++ only. QML reaches config through app.config("capture.mode") and
// keeps using string literals — QML has no access to these constants, and the
// property names are already part of that surface.
//
// Adding a key: declare it here and add its default to ConfigManager::defaults().
// The two lists are expected to match exactly.
namespace ConfigKeys
{
// capture.* — screenshot behavior and when capture is allowed at all.
inline constexpr QLatin1StringView CaptureMode{ "capture.mode" };                          // only_in_games | whitelist | always
inline constexpr QLatin1StringView CaptureBackground{ "capture.background" };              // keep the last eligible game
inline constexpr QLatin1StringView CaptureAllowedExecutables{ "capture.allowed_executables" };
inline constexpr QLatin1StringView CaptureHideBorder{ "capture.hide_border" };            // request suppression on the next WGC session
inline constexpr QLatin1StringView CaptureScreenshotFormat{ "capture.screenshot_format" }; // png | jpg
inline constexpr QLatin1StringView CaptureJpegQuality{ "capture.jpeg_quality" };           // 1-100, only when format=jpg
inline constexpr QLatin1StringView CaptureScreenshotSound{ "capture.screenshot_sound" };
inline constexpr QLatin1StringView CaptureScreenshotNotify{ "capture.screenshot_notify" };
inline constexpr QLatin1StringView CaptureScreenshotCursor{ "capture.screenshot_cursor" }; // OS mouse pointer in screenshots (#41)

// replay.* — rolling buffer and saved-clip encoding.
inline constexpr QLatin1StringView ReplayClipSound{ "replay.clip_sound" };
inline constexpr QLatin1StringView ReplayClipNotify{ "replay.clip_notify" };
inline constexpr QLatin1StringView ReplayResolution{ "replay.resolution" };
inline constexpr QLatin1StringView ReplayFps{ "replay.fps" };
inline constexpr QLatin1StringView ReplayBitrateMbps{ "replay.bitrate_mbps" };
inline constexpr QLatin1StringView ReplayLengthSeconds{ "replay.length_seconds" };   // UI set {30,60,180,300,600,900}
inline constexpr QLatin1StringView ReplaySegmentSeconds{ "replay.segment_seconds" }; // ring granularity, not in the UI
inline constexpr QLatin1StringView ReplayAuto{ "replay.auto" };                      // auto-arm master switch
inline constexpr QLatin1StringView ReplayCursor{ "replay.cursor" };                  // OS mouse pointer in replays (#41)
inline constexpr QLatin1StringView ReplayManualIdleSeconds{ "replay.manual_idle_s" }; // cold manual arm, 10-600 s

// input.* / audio.*
// Gesture timing. All three are read by the pattern recognizer; the editor
// shows the same numbers, so a notice like "waits up to 300 ms" is never a
// guess. InputShareHoldMs is the pre-0.7.3 name for the hold duration and is
// migrated into InputDefaultHoldMs once, override-only.
inline constexpr QLatin1StringView InputShareHoldMs{ "input.share_hold_ms" };      // LEGACY, read once
inline constexpr QLatin1StringView InputDefaultHoldMs{ "input.default_hold_ms" };
inline constexpr QLatin1StringView InputMultiTapIntervalMs{ "input.multi_tap_interval_ms" };
inline constexpr QLatin1StringView InputChordWindowMs{ "input.chord_window_ms" };
inline constexpr QLatin1StringView InputModernControllerSupport{ "input.modern_controller_support" }; // auto | off
// Per durable controller or explicit XInput source; absent entries keep legacy behavior.
inline constexpr QLatin1StringView InputViewBackCaptureFallback{ "input.view_back_capture_fallback" };
// Steam Input conflict help: guidance only, never touches Steam. The per-game
// acknowledgement lives under the prefix + Steam AppID: the reviewed controls
// ("gamepad.capture,gamepad.guide") or "*" when hidden for that game.
inline constexpr QLatin1StringView InputSteamConflictHelp{ "input.steam_conflict_help" };
inline constexpr QLatin1StringView InputSteamConflictAckPrefix{ "input.steam_conflict_ack." };
// Legacy on/off switch; still honoured as "off" while audio.source is "auto".
inline constexpr QLatin1StringView AudioEnabled{ "audio.enabled" };
// auto | game | desktop | off — see capture/AudioSourcePolicy.h.
inline constexpr QLatin1StringView AudioSource{ "audio.source" };

// storage.* — empty means "use the managed default root" (see CaptureLocations).
inline constexpr QLatin1StringView StorageScreenshotsRoot{ "storage.screenshots_root" };
inline constexpr QLatin1StringView StorageClipsRoot{ "storage.clips_root" };
inline constexpr QLatin1StringView StorageLogsRoot{ "storage.logs_root" }; // applied on app restart
inline constexpr QLatin1StringView LibraryAutoRemoveImports{ "library.auto_remove_imports" };

// startup.* / tray.* / sounds.* / notifications.*
inline constexpr QLatin1StringView StartupEnabled{ "startup.enabled" };
inline constexpr QLatin1StringView StartupMinimized{ "startup.minimized" };
inline constexpr QLatin1StringView SoundsEnabled{ "sounds.enabled" };
inline constexpr QLatin1StringView SoundsVolume{ "sounds.volume" };
// Capture feedback carries its own level: it is heard over a running game,
// while navigation and dialog sounds are heard in a quiet app.
inline constexpr QLatin1StringView SoundsCaptureVolume{ "sounds.capture_volume" };
inline constexpr QLatin1StringView TrayCloseToTray{ "tray.close_to_tray" };
inline constexpr QLatin1StringView TrayMinimizeToTray{ "tray.minimize_to_tray" };
inline constexpr QLatin1StringView NotificationsEnabled{ "notifications.enabled" };
// Per-notice switches under the master switch. They mute a card, never the
// feature behind it: the Steam Input help panel and the Settings controller
// warning stay visible when their toasts are off.
inline constexpr QLatin1StringView NotificationsCaptureReceived{ "notifications.capture_received" };
inline constexpr QLatin1StringView NotificationsSteamInput{ "notifications.steam_input" };
inline constexpr QLatin1StringView NotificationsControllerHidden{ "notifications.controller_hidden" };
// share.* — whether other programs on this PC may register Share destinations
// through the Share Provider API (docs/share-provider-api-v1.md). Off by
// default; read once at startup.
inline constexpr QLatin1StringView ShareExternalProviders{ "share.external_providers" };
// Master switch and per-provider switches (Settings > Sharing). Turning one
// off only hides that destination: credentials, sessions and saved
// destinations stay until the user disconnects or removes them explicitly.
// A provider's key is ShareProviderPrefix + provider id + ShareProviderSuffix.
inline constexpr QLatin1StringView ShareEnabled{ "share.enabled" };
inline constexpr QLatin1StringView ShareProviderPrefix{ "share.provider." };
inline constexpr QLatin1StringView ShareProviderSuffix{ ".enabled" };

// ui.* — application presentation preferences. The explicit value "system"
// is retained so first-run bootstrap can distinguish it from an absent key.
inline constexpr QLatin1StringView UiLanguage{ "ui.language" };
// Tray icon presentation: badge | replace | static. Badge is the default —
// the original GameHQ icon plus a small corner status badge.
inline constexpr QLatin1StringView UiTrayStatusDisplay{ "ui.tray_status_display" };
// Last-view memory (docs/product-spec.md "Navigation memory"). NavigationState
// owns the spelling and the validation; a normal launch, tray open or window
// summon restores these, Help is never restored and an explicit jump can skip
// the write entirely.
inline constexpr QLatin1StringView UiPage{ "ui.page" };                                // gallery | settings
inline constexpr QLatin1StringView UiSettingsCategory{ "ui.settings_category" };       // stable key, migrated from a legacy index
inline constexpr QLatin1StringView UiGalleryFilterCategory{ "ui.gallery_filter_category" };
inline constexpr QLatin1StringView UiGalleryFilterGame{ "ui.gallery_filter_game" };    // game id, -1 = every game
// Per-game overlay category memory: one key per game id, appended with the id
// (ui.overlay_filter.12). Dynamic keys cannot live in defaults(); NavigationState
// treats an absent or unknown entry as "all".
inline constexpr QLatin1StringView UiOverlayFilterPrefix{ "ui.overlay_filter." };
// Left sidebar presentation, one preference per surface: auto | expanded |
// collapsed. Auto's momentary open/closed state is never written.
inline constexpr QLatin1StringView UiMainSidebarMode{ "ui.main_sidebar_mode" };
inline constexpr QLatin1StringView UiOverlaySidebarMode{ "ui.overlay_sidebar_mode" };
// Mouse-resized expanded sidebar widths in logical px (main 160-360, overlay 200-420).
inline constexpr QLatin1StringView UiMainSidebarWidth{ "ui.main_sidebar_width" };
inline constexpr QLatin1StringView UiOverlaySidebarWidth{ "ui.overlay_sidebar_width" };
// Games pinned to the top of the sidebars: GamePins keys (canonical executable
// or "id:<n>"), in pin order. Never pruned automatically.
inline constexpr QLatin1StringView UiPinnedGames{ "ui.pinned_games" };
// Main-window sidebar: Help/About/Support and the language selector folded behind the divider toggle.
inline constexpr QLatin1StringView UiMainToolsCollapsed{ "ui.main_tools_collapsed" };
// Overlay layout options: control-hint footer, outer margin per edge in
// logical px (0-96, step 8) and capture-strip thumbnail size in percent
// (70-140, step 10). Interface size stays theme.overlay_scale.
inline constexpr QLatin1StringView UiOverlayShowHints{ "ui.overlay_show_hints" };
inline constexpr QLatin1StringView UiOverlayMarginLeft{ "ui.overlay_margin_left" };
inline constexpr QLatin1StringView UiOverlayMarginTop{ "ui.overlay_margin_top" };
inline constexpr QLatin1StringView UiOverlayMarginRight{ "ui.overlay_margin_right" };
inline constexpr QLatin1StringView UiOverlayMarginBottom{ "ui.overlay_margin_bottom" };
inline constexpr QLatin1StringView UiOverlayThumbnailScale{ "ui.overlay_thumbnail_scale" };
// Gap between overlay panels in logical px (0-64, step 8).
inline constexpr QLatin1StringView UiOverlaySpacing{ "ui.overlay_spacing" };
// Desktop window geometry, written debounced while the user moves or resizes.
// x/y default to WindowPlacement::kUnsetCoordinate ("never placed"), so a
// monitor left of or above the primary keeps its negative coordinates instead
// of being mistaken for an absent value.
inline constexpr QLatin1StringView UiWindowX{ "ui.window_x" };
inline constexpr QLatin1StringView UiWindowY{ "ui.window_y" };
inline constexpr QLatin1StringView UiWindowWidth{ "ui.window_width" };
inline constexpr QLatin1StringView UiWindowHeight{ "ui.window_height" };

// theme.* — appearance. Read by the QML Theme singleton, which resolves an
// unknown value back to Obsidian rather than leaving the app unpainted.
inline constexpr QLatin1StringView ThemeMainScale{ "theme.main_scale" }; // percent: 100,125,150,175,200
inline constexpr QLatin1StringView ThemeOverlayScale{ "theme.overlay_scale" };
inline constexpr QLatin1StringView ThemeActiveSkin{ "theme.active_skin" };  // see Theme.skinOrder (QML); default obsidian
// Main window frame: compact (no header) | seamless | raised | classic (the
// Windows title bar). QML reads an unknown value as compact.
inline constexpr QLatin1StringView ThemeWindowStyle{ "theme.window_style" };
// Percent multiplier (25-150) on the active skin's overlay scrim alpha, so
// "100" always means "the skin's own dimming" regardless of which skin is on.
inline constexpr QLatin1StringView ThemeOverlayScrimStrength{ "theme.overlay_scrim_strength" };

// updates.* — automatic update-check policy (docs/updater.md "Discovery").
inline constexpr QLatin1StringView UpdatesCheckAutomatically{ "updates.check_automatically" };
inline constexpr QLatin1StringView UpdatesSkippedVersion{ "updates.skipped_version" };
// Opt-in: also offer GitHub beta pre-releases (vX.Y.Z-betaN). Off by default.
inline constexpr QLatin1StringView UpdatesIncludeBetas{ "updates.include_betas" };

// internal.* — safety metadata, never shown in the UI and deliberately absent
// from ConfigManager::defaults(). ConfigManager preserves internal.* across a
// reset-all, so these keys survive "Restore all defaults" by design.
inline constexpr QLatin1StringView InternalCaptureRootHistory{ "internal.capture_root_history" };
// UpdateService's cached ETag + the last completed check time, used to gate
// automatic checks to at most once every 24h (App::init()). last_seen_version
// and pending_post_update_version are reserved for the post-update greeting
// that lands with the safe updater helper (docs/updater.md stage 6/7).
inline constexpr QLatin1StringView InternalUpdatesEtag{ "internal.updates.etag" };
inline constexpr QLatin1StringView InternalUpdatesLastCheckUtc{ "internal.updates.last_check_utc" };
// Rate-limit cooldown. Persisted so restarting GameHQ is not a way to keep
// asking an exhausted budget.
inline constexpr QLatin1StringView InternalUpdatesNextAllowedCheckUtc{ "internal.updates.next_allowed_check_utc" };
inline constexpr QLatin1StringView InternalUpdatesLastSeenVersion{ "internal.updates.last_seen_version" };
inline constexpr QLatin1StringView InternalUpdatesPendingPostUpdateVersion{ "internal.updates.pending_post_update_version" };
// Version whose bundled What's New notes the user last closed. Unlike the
// updater greeting keys above, this also covers opening About manually.
inline constexpr QLatin1StringView InternalUiWhatsNewSeenVersion{ "internal.ui.whats_new_seen_version" };
// Hidden HDR capture gate (t24/t22), enabled by default and not exposed in
// Settings. Keeping the key allows an emergency per-installation fallback.
// Even when enabled, the SDR path is still used unless HdrCapabilities reports
// the capture target's display as HDR-active AND the FP16 tone-map stage
// initializes successfully — any failure falls back to the existing SDR
// pool format, so the default changes nothing on an SDR-only machine.
inline constexpr QLatin1StringView InternalCaptureExperimentalHdr{ "internal.capture.experimental_hdr" };
inline constexpr bool InternalCaptureExperimentalHdrDefault{ true };

// #39: keep one hardware H.264 encoder for the whole recording instead of a
// new one per replay segment (that path leaks Windows handles). Hidden; set
// false to force the per-segment encoder. Unsupported hardware falls back on
// its own and logs why.
inline constexpr QLatin1StringView InternalCaptureEncoderReuse{ "internal.capture.encoder_reuse" };
inline constexpr bool InternalCaptureEncoderReuseDefault{ true };

// Group prefixes used by resetGroup() and the settings reset taxonomy.
namespace Group
{
inline constexpr QLatin1StringView Capture{ "capture" };
inline constexpr QLatin1StringView Replay{ "replay" };
inline constexpr QLatin1StringView Storage{ "storage" };
inline constexpr QLatin1StringView Startup{ "startup" };
inline constexpr QLatin1StringView Sounds{ "sounds" };
inline constexpr QLatin1StringView Tray{ "tray" };
inline constexpr QLatin1StringView Notifications{ "notifications" };
inline constexpr QLatin1StringView Ui{ "ui" };
inline constexpr QLatin1StringView Input{ "input" };
inline constexpr QLatin1StringView Audio{ "audio" };
inline constexpr QLatin1StringView Theme{ "theme" };
inline constexpr QLatin1StringView Updates{ "updates" };
} // namespace Group
} // namespace ConfigKeys
