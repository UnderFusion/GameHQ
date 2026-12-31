#include "config/SettingsApplyPolicy.h"

#include "config/ConfigKeys.h"

#include <array>

namespace
{
using Key = QLatin1StringView;

constexpr std::array restartKeys{
    ConfigKeys::ReplayResolution,
    ConfigKeys::ReplayFps,
    ConfigKeys::ReplayBitrateMbps,
    ConfigKeys::ReplayLengthSeconds,
    ConfigKeys::ReplaySegmentSeconds,
    ConfigKeys::ReplayAuto,
    ConfigKeys::AudioEnabled,
    ConfigKeys::AudioSource,
};

constexpr std::array liveKeys{
    ConfigKeys::CaptureMode,
    ConfigKeys::CaptureBackground,
    ConfigKeys::CaptureAllowedExecutables,
    ConfigKeys::CaptureHideBorder,
    ConfigKeys::CaptureScreenshotFormat,
    ConfigKeys::CaptureJpegQuality,
    ConfigKeys::CaptureScreenshotSound,
    ConfigKeys::CaptureScreenshotNotify,
    ConfigKeys::CaptureScreenshotCursor,
    ConfigKeys::ReplayClipSound,
    ConfigKeys::ReplayClipNotify,
    ConfigKeys::ReplayCursor,
    ConfigKeys::ReplayManualIdleSeconds,
    ConfigKeys::InputShareHoldMs,
    ConfigKeys::InputDefaultHoldMs,
    ConfigKeys::InputMultiTapIntervalMs,
    ConfigKeys::InputChordWindowMs,
    ConfigKeys::InputModernControllerSupport,
    ConfigKeys::InputViewBackCaptureFallback,
    ConfigKeys::InputSteamConflictHelp,
    ConfigKeys::StorageScreenshotsRoot,
    ConfigKeys::StorageClipsRoot,
    ConfigKeys::LibraryAutoRemoveImports,
    ConfigKeys::StartupEnabled,
    ConfigKeys::StartupMinimized,
    ConfigKeys::SoundsEnabled,
    ConfigKeys::SoundsVolume,
    ConfigKeys::SoundsCaptureVolume,
    ConfigKeys::TrayCloseToTray,
    ConfigKeys::TrayMinimizeToTray,
    ConfigKeys::NotificationsEnabled,
    ConfigKeys::NotificationsCaptureReceived,
    ConfigKeys::NotificationsSteamInput,
    ConfigKeys::NotificationsControllerHidden,
    ConfigKeys::ShareExternalProviders,
    ConfigKeys::ShareEnabled,
    ConfigKeys::UiLanguage,
    ConfigKeys::UiPage,
    ConfigKeys::UiSettingsCategory,
    ConfigKeys::UiGalleryFilterCategory,
    ConfigKeys::UiGalleryFilterGame,
    ConfigKeys::UiMainSidebarMode,
    ConfigKeys::UiOverlaySidebarMode,
    ConfigKeys::UiMainSidebarWidth,
    ConfigKeys::UiOverlaySidebarWidth,
    ConfigKeys::UiMainToolsCollapsed,
    ConfigKeys::UiTrayStatusDisplay,
    ConfigKeys::UiPinnedGames,
    ConfigKeys::UiOverlayShowHints,
    ConfigKeys::UiOverlayMarginLeft,
    ConfigKeys::UiOverlayMarginTop,
    ConfigKeys::UiOverlayMarginRight,
    ConfigKeys::UiOverlayMarginBottom,
    ConfigKeys::UiOverlayThumbnailScale,
    ConfigKeys::UiOverlaySpacing,
    ConfigKeys::UiWindowX,
    ConfigKeys::UiWindowY,
    ConfigKeys::UiWindowWidth,
    ConfigKeys::UiWindowHeight,
    ConfigKeys::ThemeMainScale,
    ConfigKeys::ThemeOverlayScale,
    ConfigKeys::ThemeActiveSkin,
    ConfigKeys::ThemeWindowStyle,
    ConfigKeys::ThemeOverlayScrimStrength,
    ConfigKeys::UpdatesCheckAutomatically,
    ConfigKeys::UpdatesSkippedVersion,
    ConfigKeys::UpdatesIncludeBetas,
};

template<std::size_t Size>
bool contains(const std::array<Key, Size>& keys, const QString& key)
{
    for (const Key candidate : keys) {
        if (key == candidate)
            return true;
    }
    return false;
}
}

SettingsApplyPolicy::Action SettingsApplyPolicy::actionFor(const QString& key)
{
    if (key == ConfigKeys::StorageLogsRoot)
        return Action::RestartApplication;
    return (key.startsWith(QLatin1StringView("replay.profile.")) || contains(restartKeys, key)) ? Action::RestartReplayBuffer : Action::ApplyLive;
}

bool SettingsApplyPolicy::requiresReplayBufferRestart(const QString& key)
{
    return actionFor(key) == Action::RestartReplayBuffer;
}

bool SettingsApplyPolicy::requiresReplayBufferRestart(const QStringList& keys)
{
    for (const QString& key : keys) {
        if (requiresReplayBufferRestart(key))
            return true;
    }
    return false;
}

QStringList SettingsApplyPolicy::classifiedKeys()
{
    QStringList result;
    result.reserve(static_cast<qsizetype>(restartKeys.size() + liveKeys.size() + 1));
    for (const Key key : restartKeys)
        result.append(QString(key));
    for (const Key key : liveKeys)
        result.append(QString(key));
    result.append(QString(ConfigKeys::StorageLogsRoot));
    return result;
}
