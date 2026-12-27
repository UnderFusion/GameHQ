// AppController: data/log folders, portable-profile import and diagnostics.
#include "ui/AppController.h"
#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"
#include "config/Paths.h"
#include "core/ProcessIdentity.h"
#include "input/InputDiagnostics.h"
#include "localization/NativeText.h"
#include "ui/ShellActions.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMetaMethod>
#include <QProcess>
#include <QSysInfo>
#include <QTemporaryFile>
#include <QUrl>
#include <QVariantMap>

bool AppController::portableMode() const
{
    return Paths::isPortable();
}

QString AppController::dataRoot() const
{
    return QDir::toNativeSeparators(Paths::dataDir());
}

QString AppController::logsRoot() const
{
    return QDir::toNativeSeparators(Paths::logsDir());
}

QString AppController::selectedLogsRoot() const
{
    return QDir::toNativeSeparators(
        Paths::configuredLogsDir(m_config->value(ConfigKeys::StorageLogsRoot).toString()));
}

bool AppController::customLogsRoot() const
{
    return !m_config->isDefault(ConfigKeys::StorageLogsRoot);
}

QString AppController::setLogsRoot(const QUrl& folderUrl)
{
    const QString folder = QDir::cleanPath(folderUrl.toLocalFile());
    if (!folderUrl.isLocalFile() || !QDir::isAbsolutePath(folder)
        || !QFileInfo(folder).isDir()) {
        return NativeText::get(
            //: Logs folder picker validation shown in Settings.
            //% "Choose an existing folder for logs."
            QT_TRID_NOOP("gamehq.error.logs.folder_invalid"),
            "Choose an existing folder for logs.");
    }

    QTemporaryFile probe(QDir(folder).filePath(QStringLiteral(".gamehq-write-test-XXXXXX")));
    if (!probe.open()) {
        return NativeText::get(
            //: Logs folder picker validation shown in Settings.
            //% "GameHQ cannot write to the selected logs folder."
            QT_TRID_NOOP("gamehq.error.logs.not_writable"),
            "GameHQ cannot write to the selected logs folder.");
    }
    if (folder.compare(Paths::defaultLogsDir(), Qt::CaseInsensitive) == 0)
        return resetLogsRoot();
    return storeLogsRoot(Paths::toStoredPath(folder));
}

QString AppController::resetLogsRoot()
{
    return storeLogsRoot(QStringLiteral(""));
}

QString AppController::storeLogsRoot(const QString& stored)
{
    const QVariant previous = m_config->value(ConfigKeys::StorageLogsRoot);
    if (!m_config->setValue(ConfigKeys::StorageLogsRoot, stored) || m_config->save())
        return {};
    m_config->setValue(ConfigKeys::StorageLogsRoot, previous);
    return NativeText::get(
        //: Config file save failure shown when changing the logs folder.
        //% "The logs folder setting could not be saved."
        QT_TRID_NOOP("gamehq.error.logs.save_failed"),
        "The logs folder setting could not be saved.");
}

void AppController::openDataFolder()
{
    ShellActions::openFile(Paths::dataDir());
}

void AppController::openLogsFolder()
{
    ShellActions::openFile(Paths::logsDir());
}

QString AppController::beginPortableImport(const QUrl& folderUrl)
{
    if (portableMode())
        return NativeText::get(
            //: Validation error shown in Settings before starting portable-profile import.
            //% "Portable profiles can only be imported by an installed copy of GameHQ."
            QT_TRID_NOOP("gamehq.error.portable_import.installed_copy_required"),
            "Portable profiles can only be imported by an installed copy of GameHQ.");
    if (!folderUrl.isLocalFile())
        return NativeText::get(
            //: Validation error shown in Settings before starting portable-profile import.
            //% "Select a local folder containing portable GameHQ."
            QT_TRID_NOOP("gamehq.error.portable_import.local_folder_required"),
            "Select a local folder containing portable GameHQ.");
    const QString source = QDir::cleanPath(folderUrl.toLocalFile());
    if (!QFileInfo(source + QStringLiteral("/portable.flag")).isFile()
        || !QFileInfo(source + QStringLiteral("/GameHQ.exe")).isFile()
        || !QFileInfo(source + QStringLiteral("/gamehq-data")).isDir())
        return NativeText::get(
            //: Validation error shown in Settings before starting portable-profile import.
            //% "The selected folder is not a GameHQ portable package."
            QT_TRID_NOOP("gamehq.error.portable_import.package_invalid"),
            "The selected folder is not a GameHQ portable package.");

    // Identify this process by more than its id: the importer refuses to start
    // until it can prove *this* instance has exited, and a bare id can name a
    // different program once Windows recycles it.
    const QString identity = ProcessIdentity::currentToken();
    if (identity.isEmpty())
        return NativeText::get(
            //: Portable-profile import launch failure shown in Settings.
            //% "GameHQ could not identify its own process for the import."
            QT_TRID_NOOP("gamehq.error.portable_import.process_identity_failed"),
            "GameHQ could not identify its own process for the import.");
    const QStringList arguments {
        QStringLiteral("--import-portable"), source,
        QStringLiteral("--wait-for-pid"), identity
    };
    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), arguments))
        return NativeText::get(
            //: Portable-profile import launch failure shown in Settings.
            //% "GameHQ could not start the portable import process."
            QT_TRID_NOOP("gamehq.error.portable_import.process_start_failed"),
            "GameHQ could not start the portable import process.");
    quitApplication();
    return {};
}

void AppController::quitApplication()
{
    // Tray Exit and window close share one shutdown: capture and encoder
    // teardown must finish while the GUI dispatcher is still running (#34).
    if (isSignalConnected(QMetaMethod::fromSignal(&AppController::exitRequested)))
        emit exitRequested();
    else
        QCoreApplication::quit();
}

void AppController::copyDiagnosticSummary() const
{
    QVariantMap relevant;
    for (const auto& key : {ConfigKeys::CaptureMode, ConfigKeys::ReplayAuto,
            ConfigKeys::ReplayClipNotify, ConfigKeys::ReplayClipSound,
            ConfigKeys::ReplayLengthSeconds, ConfigKeys::ReplayManualIdleSeconds,
            ConfigKeys::InputDefaultHoldMs, ConfigKeys::InputMultiTapIntervalMs})
        relevant.insert(QString(key), m_config->value(key));
    QFile log(QDir(logsRoot()).filePath(QStringLiteral("gamehq.log")));
    QByteArray tail;
    if (log.open(QIODevice::ReadOnly)) {
        log.seek(qMax<qint64>(0, log.size() - InputDiagnostics::kMaxTraceBytes));
        tail = log.read(InputDiagnostics::kMaxTraceBytes);
    }
    QString build = version() + QStringLiteral(" compiled " __DATE__ " " __TIME__ " Qt " QT_VERSION_STR);
    QFile executable(QCoreApplication::applicationFilePath());
    QCryptographicHash digest(QCryptographicHash::Sha256);
    build += executable.open(QIODevice::ReadOnly) && digest.addData(&executable)
        ? QStringLiteral(" binary-sha256=") + QString::fromLatin1(digest.result().toHex())
        : QStringLiteral(" binary-sha256=unavailable");
    const QString summary = InputDiagnostics::instance().exportBetaText(
        build, QSysInfo::kernelVersion(), relevant, QString::fromUtf8(tail));
    QGuiApplication::clipboard()->setText(summary);
}
