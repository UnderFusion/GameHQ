#include "ui/AppController.h"
#include "config/StartupManager.h"
#include "capture/AudioSourcePolicy.h"
#include "capture/CaptureUtil.h"
#include "capture/ScreenshotService.h"
#include "config/CaptureLocations.h"
#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"
#include "config/SettingsCategories.h"
#include "config/SettingsApplyPolicy.h"
#include "config/Paths.h"
#include "core/GamePins.h"
#include "core/ProcessIdentity.h"
#include "core/WindowPlacement.h"
#include "diagnostics/Logger.h"
#include "input/InputDiagnostics.h"
#include "localization/NativeText.h"
#include "localization/LanguageManager.h"
#include "storage/CaptureDatabase.h"
#include "sound/SoundEngine.h"
#include "sound/SoundLevels.h"
#include "storage/CaptureFolderWatcher.h"
#include "storage/CaptureScanner.h"
#include "ui/CaptureLibraryService.h"
#include "ui/CurrentGameService.h"
#include "ui/SettingsRouter.h"
#include "ui/GalleryModel.h"
#include "ui/ShellActions.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QDebug>
#include <QGuiApplication>
#include <QSet>
#include <QHash>
#include <QImage>
#include <QFileInfo>
#include <QFile>
#include <QSysInfo>
#include <QCryptographicHash>
#include <QProcess>
#include <QScreen>
#include <QVariantMap>
#include <QVideoFrame>
#include <QVideoSink>

#include <utility>

AppController::AppController(CaptureDatabase* db, CaptureScanner* scanner,
                             GalleryModel* gallery, GalleryModel* overlayGallery,
                             ConfigManager* config, CaptureLocations* locations,
                             StartupManager* startup, LanguageManager* languageManager,
                             QObject* parent)
    : QObject(parent)
    , m_db(db)
    , m_scanner(scanner)
    , m_gallery(gallery)
    , m_overlayGallery(overlayGallery)
    , m_config(config)
    , m_locations(locations)
    , m_startup(startup)
    , m_languageManager(languageManager)
    , m_captureLibrary(std::make_unique<CaptureLibraryService>(db, gallery, overlayGallery))
    , m_currentGame(std::make_unique<CurrentGameService>(db))
    , m_settings(std::make_unique<SettingsRouter>(startup, locations))
    , m_hdr(std::make_unique<HdrStatusMonitor>(config))
    , m_releaseNotes(languageManager)
    , m_navigation(config, this)
    , m_windowPlacement(config, this)
{
    Q_ASSERT(m_languageManager);
    // Releases up to 0.7.10 stored the settings category as a sidebar index.
    m_navigation.migrateLegacyKeys();
    connect(m_config, &ConfigManager::valueChanged,
            this, &AppController::configChanged);
    connect(m_config, &ConfigManager::valueChanged, this, [this](const QString& key) {
        if (key == ConfigKeys::UiPinnedGames)
            emit gamesChanged();
        if (key == ConfigKeys::StorageLogsRoot)
            emit logsLocationChanged();
    });
    connect(m_config, &ConfigManager::groupReset,
            this, &AppController::configGroupReset);
    connect(m_currentGame.get(), &CurrentGameService::sessionChanged, this, [this] {
        emit currentGameChanged();
        emit overlayGameChanged();
    });
    connect(m_locations, &CaptureLocations::locationsChanged,
            this, &AppController::captureLocationsChanged);

    connect(m_scanner, &CaptureScanner::scanFinished, this, &AppController::onScanFinished);
    connect(m_scanner, &CaptureScanner::foldersReconciled,
            this, &AppController::onFoldersReconciled);
    m_scanner->setThumbnailGate(m_captureLibrary->thumbnails()->gate());
    // Armed by rescan(), which runs whenever the set of capture roots can change.
    m_folderWatcher = new CaptureFolderWatcher(this);
    connect(m_folderWatcher, &CaptureFolderWatcher::scanReady,
            m_scanner, &CaptureScanner::scanAllAsync);
    connect(m_folderWatcher, &CaptureFolderWatcher::pathsChanged,
            this, &AppController::onCaptureFoldersChanged);

    connect(m_hdr.get(), &HdrStatusMonitor::statusChanged,
            this, &AppController::hdrStatusChanged);
    connect(m_hdr.get(), &HdrStatusMonitor::displayConfigurationChanged,
            this, &AppController::hdrDisplayConfigurationChanged);
}

AppController::~AppController()
{
    // Waits for a running HDR probe while everything here is still alive.
    m_hdr.reset();
    // A navigation save may still be waiting on its 500 ms debounce. The
    // config outlives this controller (App owns both), and save() does not
    // touch the disk when nothing is pending.
    m_navigation.saveNow();
}

void AppController::retranslate()
{
    m_releaseNotes.reload();
    emit translationsChanged();
}

void AppController::requestDesktopFocus()
{
    emit desktopFocusRequested();
}

QStringList AppController::watchedFolders() const
{
    return m_db->watchedFolders();
}

QString AppController::capturesRoot() const
{
    return QDir::toNativeSeparators(Paths::capturesRoot());
}

QString AppController::screenshotsRoot() const
{
    return QDir::toNativeSeparators(m_locations->screenshotsBaseRoot());
}

QString AppController::clipsRoot() const
{
    return QDir::toNativeSeparators(m_locations->clipsBaseRoot());
}

QStringList AppController::managedRoots() const
{
    QStringList roots;
    for (const QString& root : m_locations->managedRoots())
        roots.append(QDir::toNativeSeparators(root));
    return roots;
}

bool AppController::startMinimized() const
{
    return m_config->value(ConfigKeys::StartupMinimized, false).toBool();
}

QString AppController::version() const
{
    return QStringLiteral(GAMEHQ_VERSION);
}

int AppController::currentGameId() const
{
    return m_currentGame->currentGameId();
}

bool AppController::currentGameAvailable() const
{
    return m_currentGame->currentGameAvailable();
}

QString AppController::currentGameExecutableKey() const
{
    return m_currentGame->currentGameExecutableKey();
}

QString AppController::currentGameName() const
{
    return m_currentGame->currentGameName();
}

int AppController::overlayGameId() const
{
    return m_currentGame->currentGameId();
}

// Most recently captured first, with pinned games lifted above the rest.
QVariantList AppController::games() const
{
    const auto entries = m_db->listGames();
    const QStringList pinned = m_config->value(ConfigKeys::UiPinnedGames).toStringList();
    QStringList keys;
    keys.reserve(entries.size());
    for (const GameEntry& g : entries)
        keys.append(GamePins::key(g.id, g.executablePath));
    const QSet<QString> pinSet(pinned.cbegin(), pinned.cend());

    QVariantList out;
    for (int row : GamePins::pinnedFirst(keys, pinned)) {
        const GameEntry& g = entries.at(row);
        QVariantMap item;
        item.insert(QStringLiteral("id"), g.id);
        item.insert(QStringLiteral("name"), g.name);
        item.insert(QStringLiteral("iconPath"), g.iconPath);
        item.insert(QStringLiteral("pinned"), pinSet.contains(keys.at(row)));
        out.append(item);
    }
    return out;
}

void AppController::setGamePinned(int gameId, bool pinned)
{
    for (const GameEntry& g : m_db->listGames()) {
        if (g.id != gameId)
            continue;
        const QStringList before = m_config->value(ConfigKeys::UiPinnedGames).toStringList();
        const QStringList after = GamePins::withPin(before, GamePins::key(g.id, g.executablePath), pinned);
        if (after == before)
            return;
        m_config->setValue(ConfigKeys::UiPinnedGames, after);
        m_config->save();
        qInfo() << "Games:" << (pinned ? "pinned" : "unpinned") << g.name;
        return;
    }
}

void AppController::syncOverlayToForegroundGame()
{
    const bool stateChanged = m_currentGame->syncToForegroundGame();
    if (stateChanged) {
        emit currentGameChanged();
        emit overlayGameChanged();
    }
    if (m_currentGame->lastUpdateChangedGameMetadata())
        emit gamesChanged();
    if (m_overlayGallery) {
        // The game binding always follows the foreground game; only the
        // category the overlay was left on is remembered, per game.
        const int gameId = m_currentGame->currentGameAvailable() ? m_currentGame->currentGameId() : -1;
        const NavigationState::GalleryFilter filter = m_navigation.overlayFilter(gameId);
        m_overlayGallery->setFilter(filter.category, filter.gameId);
    }
}

void AppController::saveVideoFrame(QObject* videoSink, const QString& gameName,
                                   const QString& executablePath)
{
    if (!m_screenshots) {
        qWarning() << "saveVideoFrame: no screenshot service wired";
        return;
    }
    auto* sink = qobject_cast<QVideoSink*>(videoSink);
    if (!sink) {
        qWarning() << "saveVideoFrame: argument is not a QVideoSink";
        return;
    }
    // QVideoSink retains the last presented frame, so this works whether the
    // clip is paused on a chosen frame or grabbed mid-playback.
    const QImage frame = sink->videoFrame().toImage();
    m_screenshots->saveImage(frame, gameName, executablePath);
}

void AppController::updateForegroundGame(const QString& gameName, const QString& executablePath,
                                         bool confirmedGame)
{
    const bool stateChanged = m_currentGame->update(gameName, executablePath, confirmedGame);
    if (stateChanged) {
        emit currentGameChanged();
        emit overlayGameChanged();
    }

    if (m_currentGame->lastUpdateChangedGameMetadata())
        emit gamesChanged();
}

void AppController::updateReplayBufferState(ReplayBufferState::State state, const QString& gameName)
{
    if (m_replayBufferState == state && m_replayBufferGame == gameName)
        return;
    m_captureLibrary->thumbnails()->setRecording(ReplayBufferState::isRecording(state)
                                                 || state == ReplayBufferState::Starting);
    m_replayBufferState = state;
    m_replayBufferGame = gameName;
    emit replayBufferStateChanged();
}

void AppController::rescan()
{
    refreshCaptureWatchRoots();
    m_folderWatcher->requestScan();
}

void AppController::refreshCaptureWatchRoots()
{
    // The roots can change right now (a folder added or removed); the watcher
    // follows at once, the walk itself runs in the background.
    QStringList roots;
    for (const CaptureScanner::Root& root : m_scanner->roots())
        roots.append(root.path);
    m_folderWatcher->setRoots(roots);
}

void AppController::onScanFinished(int added)
{
    m_lastScanAdded = added;
    m_gallery->refresh();
    if (m_overlayGallery)
        m_overlayGallery->sync();
    emit gamesChanged();
    emit lastScanChanged();
    if (!m_navigationRestored) {
        m_navigationRestored = true;
        restoreGalleryFilter();
    }
}

void AppController::onCaptureFoldersChanged(const QStringList& paths)
{
    // A capture GameHQ just wrote is committed by its own service with the
    // game's executable path; give that commit time to land first.
    constexpr qint64 kSettleMs = kFolderSettleMs;
    // The walk, thumbnails and existence checks run on the scanner's worker;
    // a large or offline folder used to freeze the window until they ended.
    m_scanner->reconcileAsync(paths, kSettleMs);
}

void AppController::onFoldersReconciled(const QStringList& paths,
                                        const CaptureScanner::Delta& delta)
{
    if (delta.deferred)
        m_folderWatcher->recheckLater(paths, kFolderSettleMs + 500);
    m_gallery->refreshThumbnails(delta.repaired);
    if (m_overlayGallery)
        m_overlayGallery->refreshThumbnails(delta.repaired);
    if (!delta.added && !delta.hidden && !delta.restored)
        return;
    m_gallery->sync();
    if (m_overlayGallery)
        m_overlayGallery->sync();
    emit gamesChanged();
}

void AppController::toggleFavorite(int row)
{
    m_gallery->toggleFavorite(row);
}

void AppController::deleteCapture(int row) { deleteCaptureFrom(m_gallery, row); }
void AppController::openCapture(int row) { openCaptureFrom(m_gallery, row); }
void AppController::showInFolder(int row) { showInFolderFrom(m_gallery, row); }

void AppController::deleteConfirmedCaptures(const QVariantList& targets)
{
    m_captureLibrary->deleteConfirmed(targets, [this](const CaptureDeletionResult& result) {
        if (result.libraryChanged())
            emit gamesChanged();
        reportDeletionFailures(result);
    });
}

void AppController::deleteCaptures(const QVariantList& rows)
{
    // Only a library row that really went away changes the game list; a media
    // file removed without its row leaves the list exactly as it was.
    const CaptureDeletionResult result = m_captureLibrary->deleteCaptures(m_gallery, rows);
    if (result.libraryChanged())
        emit gamesChanged();
    reportDeletionFailures(result);
}

void AppController::deleteCaptureFrom(GalleryModel* model, int row)
{
    const CaptureDeletionResult result = m_captureLibrary->deleteCapture(model, row);
    if (result.libraryChanged())
        emit gamesChanged();
    reportDeletionFailures(result);
}

// A kept row is the recovery, not the explanation: without this the delete
// looks like it did nothing at all. Only the "file still in use" case is
// user-actionable; an inconsistent row is a rescan matter and stays in the log.
// Imported originals kept by policy get their own explanation.
void AppController::reportDeletionFailures(const CaptureDeletionResult& result)
{
    if (result.failed > 0)
        emit captureDeletionFailed(result.failed);
    if (result.keptImported > 0)
        emit captureDeletionKeptImported(result.keptImported);
}

void AppController::openCaptureFrom(GalleryModel* model, int row)
{
    m_captureLibrary->openCapture(model, row);
}

void AppController::showInFolderFrom(GalleryModel* model, int row)
{
    m_captureLibrary->showInFolder(model, row);
}

CaptureCommitOutcome AppController::commitCapture(const QString& filePath, const QString& type,
                                                 const QString& gameName,
                                                 const QString& executablePath)
{
    const CaptureCommitOutcome outcome =
        m_captureLibrary->commitCapture(filePath, type, gameName, executablePath);
    // An indexed capture already gave the game its row; a failed one earns none.
    const bool stateChanged = m_currentGame->update(gameName, executablePath, false);
    if (stateChanged) {
        emit currentGameChanged();
        emit overlayGameChanged();
    }
    emit gamesChanged();
    return outcome;
}

CaptureCommitOutcome AppController::commitClip(const QString& filePath, const QString& gameName,
                                               const QString& thumbnailPath,
                                               const QString& executablePath)
{
    const CaptureCommitOutcome outcome =
        m_captureLibrary->commitClip(filePath, gameName, thumbnailPath, executablePath);
    // An indexed capture already gave the game its row; a failed one earns none.
    const bool stateChanged = m_currentGame->update(gameName, executablePath, false);
    if (stateChanged) {
        emit currentGameChanged();
        emit overlayGameChanged();
    }
    emit gamesChanged();
    return outcome;
}

void AppController::rememberGameExecutable(const QString& gameName, const QString& executablePath)
{
    if (!m_db->rememberGameExecutable(gameName, executablePath))
        return;
    emit gamesChanged();
}

void AppController::addWatchedFolder(const QUrl& folderUrl)
{
    const QString path = folderUrl.toLocalFile();
    if (path.isEmpty() || importCleanupBusy())
        return;
    m_db->addWatchedFolder(path, QStringLiteral("Imported"));
    emit foldersChanged();
    rescan();
}
