#pragma once
#include <QElapsedTimer>
#include <QObject>
#include <QRect>
#include <QThreadPool>
#include <QVariantList>
#include <QUrl>
#include <memory>
#include "app/ReleaseNotes.h"
#include "capture/HdrCapabilities.h"
#include "capture/ReplayBufferState.h"
#include "ui/CaptureLibraryService.h"
#include "ui/GalleryModel.h"
#include "ui/NavigationState.h"

class CaptureDatabase;
#include "storage/CaptureScanner.h"
class CaptureFolderWatcher;
class SoundEngine;
class CaptureLocations;
class ConfigManager;
class CurrentGameService;
class LanguageManager;
class ScreenshotService;
class SettingsRouter;
class StartupManager;
class QTimer;

// The single QML-facing bridge ("app" context property). QML never talks to
// engines or Win32 directly — see docs/architecture.md dependency rules.
class QWindow;

class AppController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(GalleryModel* gallery READ gallery CONSTANT)
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(QString releaseNotesTitle READ releaseNotesTitle NOTIFY translationsChanged)
    Q_PROPERTY(QString releaseNotesVersion READ releaseNotesVersion NOTIFY translationsChanged)
    Q_PROPERTY(QString releaseNotesLocale READ releaseNotesLocale NOTIFY translationsChanged)
    Q_PROPERTY(QVariantList releaseNotesSections READ releaseNotesSections NOTIFY translationsChanged)
    Q_PROPERTY(QVariantList releaseNotesReleases READ releaseNotesReleases NOTIFY translationsChanged)
    Q_PROPERTY(QVariantList games READ games NOTIFY gamesChanged)
    Q_PROPERTY(QString category READ category NOTIFY filterChanged)
    Q_PROPERTY(int gameId READ gameId NOTIFY filterChanged)
    Q_PROPERTY(int currentGameId READ currentGameId NOTIFY currentGameChanged)
    Q_PROPERTY(bool currentGameAvailable READ currentGameAvailable NOTIFY currentGameChanged)
    Q_PROPERTY(int overlayGameId READ overlayGameId NOTIFY overlayGameChanged)
    Q_PROPERTY(QStringList watchedFolders READ watchedFolders NOTIFY foldersChanged)
    Q_PROPERTY(QString capturesRoot READ capturesRoot CONSTANT)
    Q_PROPERTY(QString screenshotsRoot READ screenshotsRoot NOTIFY captureLocationsChanged)
    Q_PROPERTY(QString clipsRoot READ clipsRoot NOTIFY captureLocationsChanged)
    Q_PROPERTY(QStringList managedRoots READ managedRoots NOTIFY captureLocationsChanged)
    Q_PROPERTY(int lastScanAdded READ lastScanAdded NOTIFY lastScanChanged)
    Q_PROPERTY(bool lastScanAvailable READ lastScanAvailable NOTIFY lastScanChanged)
    Q_PROPERTY(bool startMinimized READ startMinimized CONSTANT)
    Q_PROPERTY(bool portableMode READ portableMode CONSTANT)
    Q_PROPERTY(QString dataRoot READ dataRoot CONSTANT)
    Q_PROPERTY(QString logsRoot READ logsRoot CONSTANT)
    Q_PROPERTY(bool replayBufferActive READ replayBufferActive NOTIFY replayBufferStateChanged)
    Q_PROPERTY(ReplayBufferState::State replayBufferState READ replayBufferState NOTIFY replayBufferStateChanged)
    Q_PROPERTY(QString replayBufferGame READ replayBufferGame NOTIFY replayBufferStateChanged)
    Q_PROPERTY(bool hdrDisplayActive READ hdrDisplayActive NOTIFY hdrStatusChanged)
    // #41: Windows 10 2004 (build 19041) added pointer control to window
    // capture. Older builds always draw the pointer, so the toggles are hidden.
    Q_PROPERTY(bool cursorCaptureControlSupported READ cursorCaptureControlSupported CONSTANT)
    Q_PROPERTY(QString hdrStatusText READ hdrStatusText NOTIFY hdrStatusChanged)
    Q_PROPERTY(QString hdrDetailText READ hdrDetailText NOTIFY hdrStatusChanged)

public:
    AppController(CaptureDatabase* db, CaptureScanner* scanner,
                  GalleryModel* gallery, GalleryModel* overlayGallery,
                  ConfigManager* config, CaptureLocations* locations,
                  StartupManager* startup, LanguageManager* languageManager,
                  QObject* parent = nullptr);
    ~AppController() override;

    GalleryModel* gallery() const { return m_gallery; }
    QString version() const;
    QString releaseNotesTitle() const;
    QString releaseNotesVersion() const { return m_releaseNotes.version(); }
    QString releaseNotesLocale() const { return m_releaseNotes.locale(); }
    QVariantList releaseNotesSections() const { return m_releaseNotes.sections(); }
    QVariantList releaseNotesReleases() const { return m_releaseNotes.releases(); }
    QVariantList games() const;
    QString category() const { return m_category; }
    int gameId() const { return m_gameId; }
    int currentGameId() const;
    // cpo-p07: the session game's canonical executable key and display name. The
    // mapping game context and the Settings game row both read the SESSION here -
    // an open overlay is not a game-session transition, so it cannot retarget
    // either of them.
    QString currentGameExecutableKey() const;
    QString currentGameName() const;
    bool currentGameAvailable() const;
    int overlayGameId() const;
    QStringList watchedFolders() const;
    QString capturesRoot() const;
    QString screenshotsRoot() const;
    QString clipsRoot() const;
    QStringList managedRoots() const;
    int lastScanAdded() const { return m_lastScanAdded; }
    bool lastScanAvailable() const { return m_lastScanAdded >= 0; }
    bool startMinimized() const;
    bool portableMode() const;
    QString dataRoot() const;
    QString logsRoot() const;
    bool replayBufferActive() const { return ReplayBufferState::isRecording(m_replayBufferState); }
    ReplayBufferState::State replayBufferState() const { return m_replayBufferState; }
    QString replayBufferGame() const { return m_replayBufferGame; }
    bool hdrDisplayActive() const;
    bool cursorCaptureControlSupported() const;
    QString hdrStatusText() const;
    QString hdrDetailText() const;

    // Re-probes display HDR state and encoder support, logs the full report and
    // updates the Advanced page. Called once at startup and from its Refresh
    // button — HDR is a runtime toggle, so a cached answer goes stale silently.
    // The probe activates an encoder MFT, so it runs on m_hdrPool and the
    // result lands later on the GUI thread (aud3-p1); a request while one runs
    // is folded into a single follow-up probe.
    Q_INVOKABLE void refreshHdrStatus();
    // A display was added, removed or became primary. Coalesces the burst a
    // reconnect or HDR switch produces into one display-state refresh, run off
    // the GUI thread (t60: the owner's log shows each event's full probe,
    // encoder activation included, adding up to a 9.8 s GUI stall).
    void scheduleHdrTopologyRefresh();

    Q_INVOKABLE void setCategory(const QString& category);
    Q_INVOKABLE void setGame(int gameId);
    Q_INVOKABLE void setGameCategory(const QString& category, int gameId);
    // Same move, without touching the last-view memory. Reserved for an
    // explicit one-shot jump (the "clip saved" toast) that must not overwrite
    // the filter the user actually chose.
    Q_INVOKABLE void setGameCategoryTransient(const QString& category, int gameId);

    // Last-view memory (docs/product-spec.md "Navigation memory"). QML reads
    // these once while restoring and writes them back as the user navigates.
    Q_INVOKABLE QString restoredPage() const;
    // The rectangle the desktop window opens with, resolved against the screens
    // that are actually connected (see core/WindowPlacement.h). QML asks once
    // while the window is being created and never does screen maths itself.
    Q_INVOKABLE QRect restoredWindowGeometry() const;
    // The rectangle a running window should snap back to when Windows shrank it
    // below its minimum; returns `current` when nothing needs repairing.
    Q_INVOKABLE QRect repairedWindowGeometry(const QRectF& current) const;
    // Mixed-monitor placement (t61), decided from the monitor Windows says
    // holds the window (core/WindowPlacement.h settle()). Never moves a window
    // that is on a connected monitor to another one. Returns 0 when settled,
    // 1 when it applied a repaired rectangle, 2 when Qt's view of the displays
    // was corrected or refreshed and QML should settle again shortly.
    Q_INVOKABLE int settleWindowPlacement(QWindow* window);
    // True while Qt and Windows agree on the window's monitor and the window
    // is a normal on-screen window: only such geometry is worth saving.
    Q_INVOKABLE bool windowPlacementSettled(QWindow* window) const;
    Q_INVOKABLE void setPage(const QString& page);
    Q_INVOKABLE QString settingsCategory() const;
    Q_INVOKABLE void setSettingsCategory(const QString& category);
    Q_INVOKABLE QString overlayCategory(int gameId) const;
    Q_INVOKABLE void setOverlayCategory(int gameId, const QString& category);
    // Rewrites the current view on hide and on quit. Idempotent by design.
    Q_INVOKABLE void persistNavigationState(const QString& page);
    Q_INVOKABLE void rescan();
    Q_INVOKABLE void toggleFavorite(int row);
    // Pins a game above the unpinned ones in both sidebars (ui.pinned_games).
    Q_INVOKABLE void setGamePinned(int gameId, bool pinned);
    Q_INVOKABLE void deleteCapture(int row);     // GameHQ capture to the Recycle Bin, tombstones DB row
    Q_INVOKABLE void deleteCaptures(const QVariantList& rows);  // bulk: sorts desc, single refresh
    Q_INVOKABLE void openCapture(int row);       // default app (viewer/player)
    Q_INVOKABLE void showInFolder(int row);      // Explorer with file selected

    // Same three actions, but against an explicit model/row — needed by the
    // overlay's own GalleryModel instance (milestone 0.6), whose row indices
    // are meaningless against the main window's m_gallery.
    Q_INVOKABLE void deleteCaptureFrom(GalleryModel* model, int row);
    Q_INVOKABLE void openCaptureFrom(GalleryModel* model, int row);
    Q_INVOKABLE void showInFolderFrom(GalleryModel* model, int row);
    Q_INVOKABLE void syncOverlayToForegroundGame();

    // Save the frame currently shown by a QML video surface (its QVideoSink) as
    // a screenshot under the clip's game. Called from the overlay/lightbox when
    // Share is pressed while a clip is focused — the live frame lives in QML, so
    // C++ receives the sink and extracts the image from it.
    Q_INVOKABLE void saveVideoFrame(QObject* videoSink, const QString& gameName,
                                    const QString& executablePath = QString());
    void setScreenshotService(ScreenshotService* screenshots) { m_screenshots = screenshots; }

    Q_INVOKABLE void addWatchedFolder(const QUrl& folderUrl);
    Q_INVOKABLE void removeWatchedFolder(const QString& path);
    Q_INVOKABLE QString setCaptureRoot(const QString& kind, const QUrl& folderUrl);
    Q_INVOKABLE bool addCaptureExecutable(const QUrl& file);
    Q_INVOKABLE bool removeCaptureExecutable(const QString& path);
    Q_INVOKABLE QString resetCaptureRoot(const QString& kind);
    Q_INVOKABLE void openDataFolder();
    Q_INVOKABLE void openLogsFolder();
    // A QML top-level child (the desktop lightbox) has closed. Ask App to
    // restore the native foreground to the desktop window; requestActivate()
    // alone is not reliable under the Windows foreground lock.
    Q_INVOKABLE void requestDesktopFocus();
    Q_INVOKABLE QString beginPortableImport(const QUrl& folderUrl);
    Q_INVOKABLE void quitApplication();
    // Copies version/mode/paths to the clipboard for bug reports (Advanced page).
    Q_INVOKABLE void copyDiagnosticSummary() const;
    // Restores one settings category (a small set of related config prefixes)
    // to defaults; unlike resetAllConfig, other categories are untouched.
    Q_INVOKABLE void resetCategory(const QString& category);

    // Records a freshly-captured file (screenshot/clip) in the DB, builds its
    // thumbnail and refreshes the gallery + games sidebar. Called from App when
    // ScreenshotService (0.4) / ReplayService (0.5) produce a file.
    // Returns what the commit achieved, so the caller can tell "saved" apart
    // from "on disk but missing from the library".
    CaptureCommitOutcome commitCapture(const QString& filePath, const QString& type,
                                       const QString& gameName,
                                       const QString& executablePath = QString());

    // Like commitCapture, but for a saved replay clip (type "video") whose video
    // thumbnail was already produced by the exporter (ThumbnailService is image-only).
    CaptureCommitOutcome commitClip(const QString& filePath, const QString& gameName,
                                    const QString& thumbnailPath,
                                    const QString& executablePath = QString());
    void rememberGameExecutable(const QString& gameName, const QString& executablePath);
    void updateForegroundGame(const QString& gameName, const QString& executablePath,
                              bool recognizedGame);
    // Confirmed replay state; the compatibility bool is derived from this enum.
    void updateReplayBufferState(ReplayBufferState::State state, const QString& gameName);
    void retranslate();

    // config.json access (flat dotted keys, see ConfigManager); setConfig saves.
    Q_INVOKABLE QVariant config(const QString& key, const QVariant& fallback) const;
    Q_INVOKABLE void setConfig(const QString& key, const QVariant& value);
    // Several values from one interaction (window geometry): applied exactly
    // as setConfig would, then written once.
    Q_INVOKABLE void setConfigValues(const QVariantMap& values);
    Q_INVOKABLE QVariant configDefault(const QString& key, const QVariant& fallback = {}) const;
    Q_INVOKABLE bool configIsDefault(const QString& key) const;
    Q_INVOKABLE void resetConfig(const QString& key);
    Q_INVOKABLE void resetConfigGroup(const QString& prefix);
    Q_INVOKABLE void resetAllConfig();
    // Replay audio source: whether this Windows build can record one game's
    // audio, and the concrete game/desktop/off choice a stored value means.
    Q_INVOKABLE bool gameAudioSupported() const;
    Q_INVOKABLE QString audioSourceSelection() const;

    // Wired after construction: App builds SoundEngine long after the
    // controller, and the preview is the only thing here that needs it.
    void setSoundEngine(SoundEngine* sounds) { m_sounds = sounds; }
    // Plays the real saved-screenshot sound at the current capture level, so
    // the Settings slider is judged with the sound it actually governs.
    Q_INVOKABLE void previewCaptureSound();

signals:
    // Asks App to run the orderly capture shutdown before the event loop ends.
    void exitRequested();
    void gamesChanged();
    void filterChanged();
    void currentGameChanged();
    void overlayGameChanged();
    void foldersChanged();
    void captureLocationsChanged();
    void configChanged(const QString& key, const QVariant& value);
    void configGroupReset(const QString& prefix);
    // Any replay.* config key changed (fps, resolution, length, ...).
    void replaySettingsChanged();
    void replayBufferStateChanged();
    void lastScanChanged();
    void hdrStatusChanged();
    void translationsChanged();
    // Emitted only after a previously-probed display changes HDR/topology state.
    void hdrDisplayConfigurationChanged();
    void desktopFocusRequested();
    // At least one capture could not be deleted: its media file survived, so the
    // row stayed. Carries how many failed, so the UI can word it for one or many.
    void captureDeletionFailed(int count);
    // Delete reached captures from imported folders and left them untouched by
    // policy, so the user learns why they are still in the library.
    void captureDeletionKeptImported(int count);

private:
    void pollHdrStatus();
    void requestHdrDisplayRefresh(bool topology);
    void startHdrFullProbe();
    void applyHdrFullProbe(const capture::HdrReport& refreshed);
    void applyHdrDisplayRefresh(const capture::HdrReport& refreshed, quint64 generation,
                                bool topology);
    void reportDeletionFailures(const CaptureDeletionResult& result);
    void applyFilter(const QString& category, int gameId, NavigationState::Persist persist);
    // Navigation happens at pad speed; batching the disk write keeps browsing
    // the sidebar from rewriting config.json on every highlight move.
    void scheduleNavigationSave();
    // Applies the saved gallery filter once the scanner has published the games
    // it can be validated against.
    void restoreGalleryFilter();
    QList<int> knownGameIds() const;
    // Folder-watcher path: indexes new files, hides vanished ones and brings
    // restored ones back, then updates both galleries without a reset.
    void onCaptureFoldersChanged(const QStringList& roots);
    void onFoldersReconciled(const QStringList& roots, const CaptureScanner::Delta& delta);
    bool routeConfigChange(const QString& key, const QVariant& value);
    static constexpr qint64 kFolderSettleMs = 3000;
    void onScanFinished(int added);

    CaptureDatabase* m_db;
    CaptureScanner* m_scanner;
    CaptureFolderWatcher* m_folderWatcher = nullptr;
    GalleryModel* m_gallery;
    GalleryModel* m_overlayGallery;
    ConfigManager* m_config;
    CaptureLocations* m_locations;
    StartupManager* m_startup;
    SoundEngine* m_sounds = nullptr;
    LanguageManager* m_languageManager;
    ScreenshotService* m_screenshots = nullptr;   // owned by App; set post-construction
    std::unique_ptr<CaptureLibraryService> m_captureLibrary;
    std::unique_ptr<CurrentGameService> m_currentGame;
    std::unique_ptr<SettingsRouter> m_settings;
    ReleaseNotes m_releaseNotes;
    std::unique_ptr<NavigationState> m_navigation;
    QString m_category = QStringLiteral("all");
    int m_gameId = -1;
    bool m_navigationRestored = false;
    ReplayBufferState::State m_replayBufferState = ReplayBufferState::Stopped;
    QString m_replayBufferGame;
    capture::HdrReport m_hdr;
    bool m_hdrProbed = false;
    // Display-state refreshes run one at a time on m_hdrPool; a request while
    // one runs is folded into a single follow-up. A full probe bumps the
    // generation so an older background result is dropped, and display
    // refreshes wait for it (they would carry the old encoder answer back).
    QTimer* m_hdrTopologyTimer = nullptr;
    std::unique_ptr<QThreadPool> m_hdrPool;
    bool m_hdrFullProbeBusy = false;
    bool m_hdrFullProbePending = false;
    bool m_hdrRefreshBusy = false;
    bool m_hdrRefreshPending = false;
    bool m_hdrPendingTopology = false;
    quint64 m_hdrGeneration = 0;
    QTimer* m_hdrPollTimer = nullptr;
    QString m_lastPlacementLog;          // t61: one line per placement situation
    QElapsedTimer m_displayRefreshAsked;  // t61: last WM_DISPLAYCHANGE nudge
    QTimer* m_navigationSaveTimer = nullptr;
    int m_lastScanAdded = -1;   // -1 = not yet scanned this session
};
