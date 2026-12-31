#include "config/ConfigManager.h"
#include "config/ConfigKeys.h"
// Header-only constants (the geometry defaults and the unset sentinel), so the
// stored values and the placement rules can never drift apart.
#include "core/WindowPlacement.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QDebug>

#include <utility>

ConfigManager::ConfigManager(QString filePath, QObject* parent)
    : QObject(parent)
    , m_filePath(std::move(filePath))
{
    m_writer.setObjectName(QStringLiteral("GameHQ settings"));
    m_writer.setMaxThreadCount(1);
}

QJsonObject ConfigManager::defaults()
{
    return {
        { ConfigKeys::CaptureMode,             "only_in_games" }, // only_in_games | whitelist | always
        { ConfigKeys::CaptureBackground,       false },
        { ConfigKeys::CaptureAllowedExecutables, QJsonArray{} },
        { ConfigKeys::CaptureHideBorder,       true },           // next WGC session only
        { ConfigKeys::CaptureScreenshotFormat, "jpg" },           // jpg | png
        { ConfigKeys::CaptureJpegQuality,      90 },              // 1-100, only used when format=jpg
        { ConfigKeys::CaptureScreenshotSound,  true },
        { ConfigKeys::CaptureScreenshotNotify, true },
        // #41: Beta 3 screenshots had no Windows pointer, replays had one.
        { ConfigKeys::CaptureScreenshotCursor, false },
        { ConfigKeys::ReplayClipSound,         true },
        { ConfigKeys::ReplayClipNotify,        true },
        { ConfigKeys::ReplayResolution,        "1920x1080" },
        { ConfigKeys::ReplayFps,               30 },
        { ConfigKeys::ReplayBitrateMbps,       14 },
        // Rolling replay-buffer length, in seconds. UI dropdown exposes the
        // allowed set {30,60,180,300,600,900} (30s/1m/3m/5m/10m/15m); default 5 min.
        { ConfigKeys::ReplayLengthSeconds,     300 },
        // Internal segment granularity for the disk-backed ring (not in the UI).
        // Ring size = ceil(length_seconds / segment_seconds).
        { ConfigKeys::ReplaySegmentSeconds,    5 },
        // Always-on recording: auto-arm the replay buffer whenever a game is
        // foreground (per capture.mode). Settings → Replay is the master switch.
        { ConfigKeys::ReplayAuto,              true },
        { ConfigKeys::ReplayCursor,            true },
        { ConfigKeys::ReplayManualIdleSeconds, 90 },
        // Gesture timing. The legacy input.share_hold_ms default stays listed so
        // an existing file that still carries it canonicalizes away instead of
        // being preserved as an unknown key; InputEngine migrates a real
        // override of it into input.default_hold_ms exactly once.
        { ConfigKeys::InputShareHoldMs,        2000 },
        { ConfigKeys::InputDefaultHoldMs,      2000 },   // 250-10000
        { ConfigKeys::InputMultiTapIntervalMs, 300 },    // 120-800
        { ConfigKeys::InputChordWindowMs,      300 },    // 120-1000
        { ConfigKeys::InputModernControllerSupport, "auto" },
        { ConfigKeys::InputViewBackCaptureFallback, QJsonObject{} },
        { ConfigKeys::InputSteamConflictHelp,  true },
        { ConfigKeys::AudioEnabled,            true },
        { ConfigKeys::AudioSource,             "auto" },
        { ConfigKeys::StorageScreenshotsRoot,  "" },
        { ConfigKeys::StorageClipsRoot,        "" },
        { ConfigKeys::StorageLogsRoot,         "" },
        { ConfigKeys::LibraryAutoRemoveImports, false },
        { ConfigKeys::StartupEnabled,          false },
        { ConfigKeys::StartupMinimized,        false },
        { ConfigKeys::SoundsEnabled,           true },
        { ConfigKeys::SoundsVolume,            80 },
        { ConfigKeys::SoundsCaptureVolume,     100 },
        { ConfigKeys::TrayCloseToTray,         true },
        { ConfigKeys::TrayMinimizeToTray,      false },
        { ConfigKeys::NotificationsEnabled,    true },
        { ConfigKeys::NotificationsCaptureReceived, true },
        { ConfigKeys::NotificationsSteamInput, true },
        { ConfigKeys::NotificationsControllerHidden, true },
        { ConfigKeys::ShareExternalProviders,  false },
        { ConfigKeys::ShareEnabled,            true },
        { ConfigKeys::UiLanguage,              "system" },
        { ConfigKeys::UiTrayStatusDisplay,     "badge" },
        // Last-view memory. Defaults are the state a first run opens on, so a
        // user who never navigates keeps these out of config.json entirely.
        { ConfigKeys::UiPage,                  "gallery" },
        { ConfigKeys::UiSettingsCategory,      "general" },
        { ConfigKeys::UiGalleryFilterCategory, "all" },
        { ConfigKeys::UiGalleryFilterGame,     -1 },
        { ConfigKeys::UiMainSidebarMode,       "expanded" },
        { ConfigKeys::UiOverlaySidebarMode,    "expanded" },
        { ConfigKeys::UiMainSidebarWidth,      220 },
        { ConfigKeys::UiOverlaySidebarWidth,   260 },
        { ConfigKeys::UiMainToolsCollapsed,    false },
        { ConfigKeys::UiPinnedGames,           QJsonArray() },
        { ConfigKeys::UiOverlayShowHints,      true },
        { ConfigKeys::UiOverlayMarginLeft,     48 },
        { ConfigKeys::UiOverlayMarginTop,      48 },
        { ConfigKeys::UiOverlayMarginRight,    48 },
        { ConfigKeys::UiOverlayMarginBottom,   48 },
        { ConfigKeys::UiOverlayThumbnailScale, 100 },
        { ConfigKeys::UiOverlaySpacing,        32 },
        // Window geometry. The unset sentinel means "never placed" and makes
        // reset-all reopen centred, the way a fresh profile does.
        { ConfigKeys::UiWindowX,               WindowPlacement::kUnsetCoordinate },
        { ConfigKeys::UiWindowY,               WindowPlacement::kUnsetCoordinate },
        { ConfigKeys::UiWindowWidth,           WindowPlacement::kDefaultWidth },
        { ConfigKeys::UiWindowHeight,          WindowPlacement::kDefaultHeight },
        { ConfigKeys::ThemeMainScale,          100 },
        { ConfigKeys::ThemeOverlayScale,       100 },
        { ConfigKeys::ThemeActiveSkin,         "obsidian" },
        { ConfigKeys::ThemeWindowStyle,        "compact" },
        { ConfigKeys::ThemeOverlayScrimStrength, 100 },   // percent, 25-150
        { ConfigKeys::UpdatesCheckAutomatically, true },
        { ConfigKeys::UpdatesSkippedVersion,   "" },
        { ConfigKeys::UpdatesIncludeBetas,     false },
    };
}

QStringList ConfigManager::defaultKeys()
{
    return defaults().keys();
}

bool ConfigManager::load()
{
    m_overrides = {};
    m_dirty = true;   // until a file is read back exactly
    QFile file(m_filePath);
    if (!file.exists())
        return true; // first run → defaults
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "Config: cannot read" << m_filePath;
        return false;
    }
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        qWarning() << "Config: parse error in" << m_filePath << err.errorString();
        return false;
    }
    // Persisted JSON stores overrides only. Older releases wrote every default
    // into the file; values equal to today's defaults are safely canonicalized
    // away while unknown keys remain untouched for forward compatibility.
    const QJsonObject loaded = doc.object();
    const QJsonObject builtIns = defaults();
    bool canonicalized = false;
    for (auto it = loaded.begin(); it != loaded.end(); ++it) {
        if (builtIns.contains(it.key()) && builtIns.value(it.key()) == it.value()
            && !preservesExplicitDefault(it.key())) {
            canonicalized = true;
            continue;
        }
        m_overrides.insert(it.key(), it.value());
    }
    // The file says exactly what memory holds unless defaults were dropped;
    // then the next save rewrites it, as before.
    m_dirty = canonicalized;
    return true;
}

ConfigManager::LoadResult ConfigManager::loadOrQuarantine()
{
    m_quarantinedPath.clear();
    if (!QFile::exists(m_filePath)) {
        m_overrides = {};
        m_dirty = true;   // the first save creates the file
        return LoadResult::Missing;
    }
    if (load())
        return LoadResult::Loaded;

    // The file exists but could not be understood. Starting on defaults is the
    // right recovery, but the next save() would overwrite the only copy of the
    // user's settings, so preserve it first and only then continue. Failing to
    // preserve it is not recoverable: silently destroying settings is worse
    // than refusing to start.
    const QString stamp = QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    QString target = m_filePath + QStringLiteral(".corrupt-") + stamp + QStringLiteral(".json");
    for (int attempt = 2; QFile::exists(target) && attempt < 100; ++attempt) {
        target = m_filePath + QStringLiteral(".corrupt-") + stamp + QStringLiteral("-")
            + QString::number(attempt) + QStringLiteral(".json");
    }
    if (!QFile::rename(m_filePath, target)) {
        qWarning() << "Config: could not preserve the unreadable config as" << target;
        return LoadResult::Unrecoverable;
    }
    m_quarantinedPath = target;
    m_overrides = {};
    m_dirty = true;
    qWarning() << "Config: preserved the unreadable settings file as" << target
               << "and started with defaults";
    return LoadResult::Quarantined;
}

bool ConfigManager::saveEdit(const std::function<void()>& edit, QStringList& effectiveChanges,
                             const QString& resetPrefix)
{
    effectiveChanges.clear();
    const auto previous = m_overrides;
    const bool dirty = m_dirty;
    QSignalBlocker blocker(this);
    edit();
    if (!save()) {
        m_overrides = previous;
        m_dirty = dirty;
        return false;
    }
    const auto builtIns = defaults();
    QStringList keys = previous.keys() + m_overrides.keys();
    keys.removeDuplicates();
    blocker.unblock();
    for (const auto& key : keys) {
        if (previous.value(key) == m_overrides.value(key))
            continue;
        const auto old = previous.contains(key) ? previous.value(key) : builtIns.value(key);
        if (old.toVariant() != value(key))
            effectiveChanges.append(key);
        emit valueChanged(key, value(key));
    }
    if (!resetPrefix.isNull() && previous != m_overrides)
        emit groupReset(resetPrefix);
    return true;
}

bool ConfigManager::save() const
{
    // An unchanged value used to rewrite the whole file (and its temp file
    // and rename) on every settings interaction.
    if (!m_dirty)
        return true;
    // An older snapshot must not replace the file after this write.
    m_writer.waitForDone();
    if (!writeFile(m_filePath, m_overrides))
        return false;   // still dirty: the next save retries
    m_dirty = false;
    ++m_fileWrites;
    ++m_saves;
    return true;
}

bool ConfigManager::writeFile(const QString& path, const QJsonObject& overrides)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "Config: cannot write" << path;
        return false;
    }
    const QByteArray contents = QJsonDocument(overrides).toJson(QJsonDocument::Indented);
    if (file.write(contents) != contents.size()) {
        qWarning() << "Config: cannot write" << path << file.errorString();
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        qWarning() << "Config: cannot replace" << path << file.errorString();
        return false;
    }
    return true;
}

void ConfigManager::saveInBackground()
{
    if (!m_dirty)
        return;
    if (m_backgroundSave) {
        m_backgroundSaveAgain = true;   // one write at a time, the last one wins
        return;
    }
    m_backgroundSave = true;
    m_writer.start([this, path = m_filePath, snapshot = m_overrides, saves = m_saves] {
        const bool written = writeFile(path, snapshot);
        // The destructor waits for this worker, so `this` is alive here.
        QMetaObject::invokeMethod(this, [this, snapshot, written, saves] {
            m_backgroundSave = false;
            if (written) {
                ++m_fileWrites;
                // Unless save() has replaced the file since.
                if (saves == m_saves && m_overrides == snapshot)
                    m_dirty = false;
            }
            if (std::exchange(m_backgroundSaveAgain, false))
                saveInBackground();
        }, Qt::QueuedConnection);
    });
}

ConfigManager::~ConfigManager()
{
    m_writer.waitForDone();
    if (m_backgroundSaveAgain && m_dirty)
        writeFile(m_filePath, m_overrides);   // a change made during the last write
}

QVariant ConfigManager::value(const QString& key, const QVariant& fallback) const
{
    const QJsonValue overrideValue = m_overrides.value(key);
    if (!overrideValue.isUndefined())
        return overrideValue.toVariant();
    return defaultValue(key, fallback);
}

bool ConfigManager::hasExplicitValue(const QString& key) const
{
    return m_overrides.contains(key);
}

bool ConfigManager::preservesExplicitDefault(const QString& key)
{
    return key == ConfigKeys::UiLanguage;
}

bool ConfigManager::setCaptureExecutableAllowed(const QString& path, bool allowed)
{
    const QStringList before = value(ConfigKeys::CaptureAllowedExecutables).toStringList();
    QStringList after = before;
    if (allowed) {
        const QFileInfo file(path);
        const QString canonical = file.canonicalFilePath();
        if (!file.isAbsolute() || !file.isFile() || canonical.isEmpty()
            || !canonical.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive))
            return false;
        if (!after.contains(canonical, Qt::CaseInsensitive))
            after.append(canonical);
    } else {
        // A removed or uninstalled executable must still be removable from the list.
        after.removeAll(path);
    }
    if (after == before)
        return true;
    setValue(ConfigKeys::CaptureAllowedExecutables, after);
    if (save())
        return true;
    setValue(ConfigKeys::CaptureAllowedExecutables, before);
    return false;
}

bool ConfigManager::setValue(const QString& key, const QVariant& value)
{
    if (this->value(key) == value
        && (m_overrides.contains(key) || !preservesExplicitDefault(key)))
        return false;

    const QJsonValue jsonValue = QJsonValue::fromVariant(value);
    const QJsonObject builtIns = defaults();
    if (builtIns.contains(key) && builtIns.value(key) == jsonValue
        && !preservesExplicitDefault(key))
        m_overrides.remove(key);
    else
        m_overrides.insert(key, jsonValue);
    m_dirty = true;
    emit valueChanged(key, this->value(key));
    return true;
}

QVariant ConfigManager::defaultValue(const QString& key, const QVariant& fallback) const
{
    const QJsonValue v = defaults().value(key);
    return v.isUndefined() ? fallback : v.toVariant();
}

bool ConfigManager::isDefault(const QString& key) const
{
    return !m_overrides.contains(key);
}

QStringList ConfigManager::overriddenKeys(const QString& prefix) const
{
    if (prefix.isEmpty())
        return m_overrides.keys();

    const QString normalized = prefix.endsWith(QLatin1Char('.'))
        ? prefix : prefix + QLatin1Char('.');
    QStringList keys;
    for (auto it = m_overrides.constBegin(); it != m_overrides.constEnd(); ++it) {
        if (it.key().startsWith(normalized))
            keys.append(it.key());
    }
    return keys;
}

bool ConfigManager::resetValue(const QString& key)
{
    if (!m_overrides.contains(key))
        return false;
    m_overrides.remove(key);
    m_dirty = true;
    emit valueChanged(key, defaultValue(key));
    return true;
}

bool ConfigManager::resetGroup(const QString& prefix)
{
    const QString normalized = prefix.endsWith(QLatin1Char('.'))
        ? prefix : prefix + QLatin1Char('.');
    QStringList removed;
    for (auto it = m_overrides.constBegin(); it != m_overrides.constEnd(); ++it) {
        if (it.key().startsWith(normalized))
            removed.append(it.key());
    }
    for (const QString& key : removed) {
        m_overrides.remove(key);
        m_dirty = true;
        emit valueChanged(key, defaultValue(key));
    }
    if (!removed.isEmpty())
        emit groupReset(prefix);
    return !removed.isEmpty();
}

bool ConfigManager::resetAll()
{
    // internal.* entries are safety metadata rather than user settings. In
    // particular, capture-root history must survive Restore all so old media
    // remains discoverable without moving or deleting it.
    QStringList removed;
    for (auto it = m_overrides.constBegin(); it != m_overrides.constEnd(); ++it) {
        if (!it.key().startsWith(QStringLiteral("internal.")))
            removed.append(it.key());
    }
    if (removed.isEmpty())
        return false;
    for (const QString& key : removed) {
        m_overrides.remove(key);
        m_dirty = true;
        emit valueChanged(key, defaultValue(key));
    }
    emit groupReset(QString());
    return true;
}
