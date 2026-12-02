#pragma once
#include <QObject>
#include <QQmlApplicationEngine>
#include <memory>

class ConfigManager;
class LocaleRegistry;
class LanguageManager;
class LanguagePreference;
class CaptureLocations;
class StartupManager;
class CaptureDatabase;
class CaptureScanner;
namespace share { class Service; }
namespace share::external { class ExternalProviderHost; }
namespace share { struct TelegramWiring; }
class GalleryModel;
class AppController;
class TrayIcon;
class HotkeyManager;
class OverlayManager;
class SoundEngine;
class InputEngine;
class GameSessionPresetBinder;
class ScreenshotService;
class FramePumpService;
class NotificationCenter;
class SteamInputHelper;
class UpdateService;
class IntegrationService;
class ForegroundApi;
class ForegroundAcquirer;
class QTimer;
namespace ModernInput { class GameInputFocusController; }

// Owns application lifecycle: paths → logging → config → database →
// scanner/model/controller → tray → QML UI.
class App : public QObject
{
    Q_OBJECT
public:
    explicit App(QObject* parent = nullptr);
    ~App() override;

    // Returns false on fatal init failure (already logged).
    bool init();
    void requestExit();
    void setPostUpdateValidation(bool enabled);
    void recordPostUpdateSuccess(const QString& version);
    void completePostUpdateValidation();

private:
    void showWindow();
    void focusDesktopWindow();
    void openGallery();
    void toggleDesktopWindow();
    void releaseGameCursorConfinement();

    // init() calls these wiring steps
    // at fixed points; their order and position there are part of the startup
    // contract (object creation and connection order), so do not reorder.
    void wireCaptureFeedback();
    void wireCaptureDeletionFeedback();
    void wireTray();
    void wireUpdates();
    void wireUpdatePreparation();
    void armUpdateChecks();
    void wireInput();
    void wireShare();

    std::unique_ptr<ConfigManager> m_config;
    std::unique_ptr<LocaleRegistry> m_localeRegistry;
    std::unique_ptr<LanguageManager> m_languageManager;
    std::unique_ptr<LanguagePreference> m_languagePreference;
    std::unique_ptr<CaptureLocations> m_locations;
    std::unique_ptr<StartupManager> m_startup;
    std::unique_ptr<CaptureDatabase> m_db;
    std::unique_ptr<CaptureScanner> m_scanner;
    std::unique_ptr<GalleryModel> m_gallery;
    // Separate instance for the overlay (milestone 0.6) so its own category/
    // game filter never clashes with the main window's.
    std::unique_ptr<GalleryModel> m_overlayGallery;
    std::unique_ptr<AppController> m_controller;
    std::unique_ptr<TrayIcon> m_tray;
    std::unique_ptr<HotkeyManager> m_hotkeys;
    // cpo-o06c: the one owner of the process-wide GameInput focus policy.
    // Declared BEFORE the overlay and the input engine, so it is destroyed after
    // both: the overlay requests transitions from it and the input stack attaches
    // the runtime to it, so neither may outlive it.
    std::unique_ptr<ModernInput::GameInputFocusController> m_gameInputFocus;
    std::unique_ptr<OverlayManager> m_overlay;
    std::unique_ptr<SoundEngine> m_sounds;
    std::unique_ptr<InputEngine> m_input;
    // cpo-p07: the game session -> mapping game context seam.
    std::unique_ptr<GameSessionPresetBinder> m_gameSessionPresets;
    std::unique_ptr<ScreenshotService> m_screenshots;
    std::unique_ptr<FramePumpService> m_framePump;
    std::unique_ptr<NotificationCenter> m_notify;
    std::unique_ptr<SteamInputHelper> m_steamInput;
    std::unique_ptr<UpdateService> m_updates;
    std::unique_ptr<IntegrationService> m_integration;
    std::unique_ptr<share::Service> m_share;   // Share Platform (docs/share-platform.md)
    // Out-of-process Share providers (docs/share-provider-api-v1.md). Declared
    // after m_share so it is destroyed first and unregisters its providers.
    std::unique_ptr<share::external::ExternalProviderHost> m_shareProviders;
    // Telegram providers' owned helpers; declared after m_share so they go first.
    std::unique_ptr<share::TelegramWiring> m_telegramWiring;
    // Wakes periodically to see if the 24h automatic-check window has passed
    // (see the update-check policy block in wireUpdates()). Manual checkNow() from
    // QML bypasses this entirely.
    QTimer* m_updateCheckTimer = nullptr;
    QTimer* m_updatePreparationTimer = nullptr;
    bool m_updateScreenshotsReady = false;
    bool m_updateReplayReady = false;
    bool m_postUpdateValidation = false;
    // Set when startup had to preserve an unreadable settings file, so the user
    // can be told once where it went.
    QString m_configQuarantinedPath;
    bool m_inputStarted = false;
    bool m_pendingActivation = false;
    bool m_pendingOpenGallery = false;
    // Hold-PS desktop summon: the foreground reader, the retrying focus
    // acquirer, and the window the foreground was taken from ("return
    // address" for the second hold, validated by pid before it is used).
    std::unique_ptr<ForegroundApi> m_foregroundApi;
    ForegroundAcquirer* m_desktopFocus = nullptr;
    void* m_desktopReturnTarget = nullptr;
    // Owning process of m_desktopReturnTarget, checked before reuse.
    unsigned long m_desktopReturnPid = 0;
    QQmlApplicationEngine m_engine;
};
