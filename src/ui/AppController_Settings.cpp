// AppController: Settings-page configuration access and resets.
#include "ui/AppController.h"
#include "config/StartupManager.h"
#include "capture/AudioSourcePolicy.h"
#include "capture/CaptureUtil.h"
#include "config/CaptureLocations.h"
#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"
#include "config/SettingsApplyPolicy.h"
#include "config/SettingsCategories.h"
#include "localization/NativeText.h"
#include "sound/SoundEngine.h"
#include "sound/SoundLevels.h"
#include "storage/CaptureDatabase.h"
#include "ui/SettingsRouter.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QPointer>
#include <QUrl>
#include <algorithm>

namespace
{
bool parseCaptureKind(const QString& value, CaptureLocations::Kind& kind)
{
    if (value == QStringLiteral("screenshots")) {
        kind = CaptureLocations::Kind::Screenshots;
        return true;
    }
    if (value == QStringLiteral("clips")) {
        kind = CaptureLocations::Kind::Clips;
        return true;
    }
    return false;
}

bool changesProtectedCaptureRoots(const QString& key)
{
    return key == ConfigKeys::StorageScreenshotsRoot || key == ConfigKeys::StorageClipsRoot
        || key == ConfigKeys::InternalCaptureRootHistory;
}

QString importCleanupBusyText()
{
    return NativeText::get(
        //: Shown when a managed folder change must wait for library cleanup.
        //% "Import cleanup in progress…"
        QT_TRID_NOOP("gamehq.settings.library.cleanup.working"),
        "Import cleanup in progress…");
}

}

void AppController::refreshCaptureRootHealth()
{
    QStringList roots{m_locations->screenshotsBaseRoot()};
    if (m_locations->clipsBaseRoot().compare(roots.first(), Qt::CaseInsensitive) != 0)
        roots.append(m_locations->clipsBaseRoot());
    const quint64 generation = ++m_rootHealthGeneration;
    const QPointer<AppController> self(this);
    QThreadPool::globalInstance()->start([self, roots, generation] {
        QStringList unavailable;
        for (const QString& root : roots) {
            if (!CaptureLocations::isUsable(root))
                unavailable.append(QDir::toNativeSeparators(root));
        }
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, unavailable, generation] {
            if (!self || generation != self->m_rootHealthGeneration
                || unavailable == self->m_unavailableCaptureRoots)
                return;
            self->m_unavailableCaptureRoots = unavailable;
            emit self->unavailableCaptureRootsChanged();
        }, Qt::QueuedConnection);
    });
}

QString AppController::setCaptureRoot(const QString& kindValue, const QUrl& folderUrl)
{
    if (importCleanupBusy())
        return importCleanupBusyText();
    CaptureLocations::Kind kind;
    if (!parseCaptureKind(kindValue, kind))
        return NativeText::get(
            //: Internal capture-location validation failure shown in Settings.
            //% "The capture type is invalid."
            QT_TRID_NOOP("gamehq.error.capture_location.type_invalid"),
            "The capture type is invalid.");
    if (!folderUrl.isLocalFile())
        return NativeText::get(
            //: Capture-location validation error shown in Settings.
            //% "Choose a local folder."
            QT_TRID_NOOP("gamehq.error.capture_location.local_folder_required"),
            "Choose a local folder.");

    QString error;
    if (!m_locations->setBaseRoot(kind, folderUrl.toLocalFile(), &error))
        return error;
    rescan();
    return {};
}

bool AppController::addCaptureExecutable(const QUrl& file)
{
    return file.isLocalFile() && m_config->setCaptureExecutableAllowed(file.toLocalFile(), true);
}

bool AppController::removeCaptureExecutable(const QString& path)
{
    return m_config->setCaptureExecutableAllowed(path, false);
}

QString AppController::resetCaptureRoot(const QString& kindValue)
{
    if (importCleanupBusy())
        return importCleanupBusyText();
    CaptureLocations::Kind kind;
    if (!parseCaptureKind(kindValue, kind))
        return NativeText::get(
            //% "The capture type is invalid."
            QT_TRID_NOOP("gamehq.error.capture_location.type_invalid"),
            "The capture type is invalid.");

    QString error;
    if (!m_locations->resetBaseRoot(kind, &error))
        return error;
    rescan();
    return {};
}

void AppController::removeWatchedFolder(const QString& path)
{
    ImportedCaptureCleanup::Request request;
    request.kind = ImportedCaptureCleanup::Kind::Unwatch;
    request.folder = path;
    request.cleanOnUnwatch = m_config->value(ConfigKeys::LibraryAutoRemoveImports).toBool();
    requestImportCleanup(std::move(request));
}

void AppController::previewImportCleanup()
{
    requestImportCleanup({});
}

void AppController::cleanUpImports(bool includeFavorites)
{
    if (m_importCleanupToken.isEmpty())
        return;
    ImportedCaptureCleanup::Request request;
    request.kind = ImportedCaptureCleanup::Kind::Manual;
    request.includeFavorites = includeFavorites;
    request.previewToken = m_importCleanupToken;
    requestImportCleanup(std::move(request));
}

void AppController::requestImportCleanup(ImportedCaptureCleanup::Request request)
{
    using namespace ImportedCaptureCleanup;
    if (importCleanupBusy())
        return;
    const Kind kind = request.kind;
    const bool reportUnwatch = request.cleanOnUnwatch;
    const QPointer<AppController> self(this);
    if (!m_scanner->importCleanup(std::move(request), [self, kind, reportUnwatch](const Result& result) {
            if (!self)
                return;
            const bool preview = kind == Kind::Preview || result.status == Status::PreviewChanged;
            self->m_importCleanupToken = preview ? result.previewToken : QByteArray();
            if (result.removed > 0) {
                const QSet<qint64> ids(result.removedIds.cbegin(), result.removedIds.cend());
                self->m_gallery->removeLibraryRecords(ids);
                if (self->m_overlayGallery)
                    self->m_overlayGallery->removeLibraryRecords(ids);
                emit self->gamesChanged();
            }
            if (result.unwatched) {
                emit self->foldersChanged();
                self->refreshCaptureWatchRoots();
            }
            self->m_importCleanupBusy = false;
            emit self->importCleanupBusyChanged();
            if (kind == Kind::Unwatch && !reportUnwatch && result.status == Status::Ok)
                return;
            emit self->importCleanupFinished({
                {QStringLiteral("ok"), result.status != Status::Failed},
                {QStringLiteral("preview"), preview},
                {QStringLiteral("changed"), result.status == Status::PreviewChanged},
                {QStringLiteral("screenshots"), result.screenshots},
                {QStringLiteral("videos"), result.videos},
                {QStringLiteral("favoriteScreenshots"), result.favoriteScreenshots},
                {QStringLiteral("favoriteVideos"), result.favoriteVideos},
                {QStringLiteral("removed"), result.removed},
                {QStringLiteral("cacheFailures"), result.cacheFailures}
            });
        }))
        return;
    m_importCleanupBusy = true;
    emit importCleanupBusyChanged();
}

QVariant AppController::config(const QString& key, const QVariant& fallback) const
{
    return m_config->value(key, fallback);
}

void AppController::setConfig(const QString& key, const QVariant& value)
{
    setConfigValues({{key, value}});
}

void AppController::rejectSettings(const QStringList& keys)
{
    if (keys.contains(ConfigKeys::StartupEnabled))
        m_startup->setEnabled(m_config->value(ConfigKeys::StartupEnabled).toBool());
    for (const auto& key : keys)
        emit configChanged(key, m_config->value(key));
    emit settingsSaveFailed();
}

void AppController::setConfigValues(const QVariantMap& values)
{
    QVariantMap plain;
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        if (routeConfigChange(it.key(), it.value()))
            plain.insert(it.key(), it.value());
    if (plain.isEmpty())
        return;
    QStringList changed;
    if (!m_config->saveEdit([&] {
            for (auto it = plain.cbegin(); it != plain.cend(); ++it)
                m_config->setValue(it.key(), it.value());
        }, changed)) {
        rejectSettings(plain.keys());
        return;
    }
    if (SettingsApplyPolicy::requiresReplayBufferRestart(changed))
        emit replaySettingsChanged();
}

// Returns true when the caller should store the value in ConfigManager.
bool AppController::routeConfigChange(const QString& key, const QVariant& value)
{
    if (importCleanupBusy() && changesProtectedCaptureRoots(key)) {
        emit configChanged(key, m_config->value(key));
        return false;
    }
    switch (m_settings->change(key, value)) {
    case SettingsRouter::Outcome::Rejected:
        emit configChanged(key, m_config->value(key, false));
        return false;
    case SettingsRouter::Outcome::Rescan:
        rescan();
        return false;
    case SettingsRouter::Outcome::Consumed:
        return false;
    case SettingsRouter::Outcome::Plain:
        break;
    }
    return true;
}

bool AppController::gameAudioSupported() const
{
    return AudioSourcePolicy::isProcessLoopbackBuild(CaptureUtil::windowsBuildNumber());
}

QString AppController::audioSourceSelection() const
{
    return AudioSourcePolicy::effectiveSelection(
        m_config->value(ConfigKeys::AudioSource, QStringLiteral("auto")).toString(),
        m_config->value(ConfigKeys::AudioEnabled, true).toBool(), gameAudioSupported());
}

QVariant AppController::configDefault(const QString& key, const QVariant& fallback) const
{
    return m_config->defaultValue(key, fallback);
}

bool AppController::configIsDefault(const QString& key) const
{
    return m_config->isDefault(key);
}

bool AppController::resetConfig(const QString& key)
{
    if (importCleanupBusy() && changesProtectedCaptureRoots(key))
        return false;
    switch (m_settings->reset(key)) {
    case SettingsRouter::Outcome::Rejected:
    case SettingsRouter::Outcome::Consumed:
        rejectSettings({key});
        return false;
    case SettingsRouter::Outcome::Rescan:
        rescan();
        return true;
    case SettingsRouter::Outcome::Plain:
        break;
    }
    QStringList changed;
    if (!m_config->saveEdit([&] { m_config->resetValue(key); }, changed)) {
        rejectSettings({key});
        return false;
    }
    if (SettingsApplyPolicy::requiresReplayBufferRestart(changed))
        emit replaySettingsChanged();
    return true;
}

bool AppController::resetConfigGroup(const QString& prefix)
{
    return resetSettings(prefix, false);
}

bool AppController::resetAllConfig()
{
    return resetSettings(QStringLiteral(""), true);
}

bool AppController::resetSettings(const QString& prefix, bool all)
{
    auto keys = m_config->overriddenKeys(prefix);
    if (importCleanupBusy() && (prefix.isEmpty() ||
        std::any_of(keys.cbegin(), keys.cend(), changesProtectedCaptureRoots)))
        return false;
    const bool storage = all || prefix == QStringLiteral("storage");
    if (all || prefix == QStringLiteral("startup")) {
        if (!m_startup->setEnabled(false)) {
            emit settingsSaveFailed();
            return false;
        }
        if (!keys.contains(ConfigKeys::StartupEnabled))
            keys.append(ConfigKeys::StartupEnabled);
    }
    if (storage)
        m_locations->preserveCurrentRoots();
    QStringList changed;
    if (!m_config->saveEdit([&] {
            if (all)
                m_config->resetAll();
            else
                m_config->resetGroup(prefix);
        }, changed, prefix)) {
        rejectSettings(keys);
        return false;
    }
    if (SettingsApplyPolicy::requiresReplayBufferRestart(changed))
        emit replaySettingsChanged();
    if (storage && !changed.isEmpty())
        rescan();
    return true;
}

// The preview deliberately goes through the ordinary play path: it obeys the
// UI-sounds master switch and the capture level exactly as a real capture
// does, so what the user hears here is what a capture will sound like.
void AppController::previewCaptureSound()
{
    if (!m_sounds) {
        qWarning() << "Sound preview requested before the sound engine exists";
        return;
    }
    m_sounds->play(SoundLevels::previewEvent());
}

bool AppController::resetCategory(const QString& category)
{
    if (importCleanupBusy() && category == QStringLiteral("Capture"))
        return false;
    for (const QString& prefix : SettingsCategories::groups().value(category))
        if (!resetConfigGroup(prefix)) return false;
    for (const QString& key : SettingsCategories::keys().value(category))
        if (!resetConfig(key)) return false;
    return true;
}

bool AppController::cursorCaptureControlSupported() const
{
    return CaptureUtil::windowsBuildNumber() >= 19041;
}
