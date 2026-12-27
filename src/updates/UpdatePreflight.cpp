#include "updates/UpdatePreflight.h"
#include "updates/UpdateFileWork.h"
#include "core/UpdateMaintenance.h"
#include "localization/NativeText.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStorageInfo>
#include <QtLogging>
#include <QDebug>

namespace UpdatePreflight
{
void retireCompletedUpdate(const QString &packageRoot)
{
    const std::filesystem::path root = packageRoot.toStdWString();
    const maintenance::RecoveryInfo previous = maintenance::assessRecovery(root);
    // A phase that needs no recovery is a completed one.
    if (previous.action != maintenance::RecoveryAction::None || previous.phase.empty())
        return;
    std::string error;
    if (maintenance::cleanupCompleted(root, error))
        qInfo() << "Previous update recovery artifacts cleaned";
    else
        qWarning().noquote() << "Previous update cleanup will be retried:"
                             << QString::fromStdString(error);
}

void queueCompletedCleanup(const QString &packageRoot)
{
    // Serialize the entire phase read and retirement with download preflight.
    // If preflight won, there is no completed marker left and any newly
    // downloaded files belong to the next transaction.
    UpdateFileWork::pool().start([packageRoot] { retireCompletedUpdate(packageRoot); });
}

bool check(const QString &packageRoot, qint64 downloadBytes, QString &error)
{
    error.clear();
    const QString root = QDir::cleanPath(QFileInfo(packageRoot).absoluteFilePath());
    if (root.startsWith(QStringLiteral("//")) || root.startsWith(QStringLiteral("\\\\"))) {
        error = NativeText::get(
            //: Update preflight failure shown before downloading or installing.
            //% "Automatic updating is not supported from a network share. Use the release page instead."
            QT_TRID_NOOP("gamehq.error.update.preflight.network_share"),
            "Automatic updating is not supported from a network share. Use the release page instead.");
        return false;
    }
    if (root.size() > 180) {
        error = NativeText::get(
            //: Update preflight failure shown before downloading or installing.
            //% "This installation path is too long for safe automatic replacement. Use a shorter local path."
            QT_TRID_NOOP("gamehq.error.update.preflight.path_too_long"),
            "This installation path is too long for safe automatic replacement. Use a shorter local path.");
        return false;
    }
    const QString launcher = QDir(root).filePath(QStringLiteral("GameHQ.exe"));
    const QString app = QDir(root).filePath(QStringLiteral("app/GameHQ.exe"));
    const QString helper = QDir(root).filePath(QStringLiteral("GameHQUpdater.exe"));
    if (!QFileInfo(launcher).isFile() || !QFileInfo(app).isFile()
        || !QFileInfo(helper).isFile() || !QFileInfo(helper).isExecutable()) {
        error = NativeText::get(
            //: Update preflight failure shown before downloading or installing.
            //% "Automatic updating is available only in a complete packaged GameHQ installation."
            QT_TRID_NOOP("gamehq.error.update.preflight.package_incomplete"),
            "Automatic updating is available only in a complete packaged GameHQ installation.");
        return false;
    }
    const QString update = QDir(root).filePath(QStringLiteral(".update"));
    const auto recovery = maintenance::assessRecovery(root.toStdWString());
    if (recovery.action != maintenance::RecoveryAction::None || !recovery.phase.empty()) {
        error = NativeText::get(
            //: Update preflight failure shown while an earlier update is recovering.
            //% "A previous update must finish recovery before another update can start."
            QT_TRID_NOOP("gamehq.error.update.preflight.recovery_pending"),
            "A previous update must finish recovery before another update can start.");
        return false;
    }
    QStorageInfo storage(root);
    if (!storage.isValid() || !storage.isReady() || storage.isReadOnly()) {
        error = NativeText::get(
            //: Update preflight failure shown before downloading or installing.
            //% "The GameHQ installation is not on a writable local volume."
            QT_TRID_NOOP("gamehq.error.update.preflight.volume_not_writable"),
            "The GameHQ installation is not on a writable local volume.");
        return false;
    }
    const QByteArray fs = storage.fileSystemType().toLower();
    if (fs != "ntfs" && fs != "refs") {
        error = NativeText::get(
            //: Update preflight failure shown on an unsupported Windows filesystem.
            //% "Automatic updating currently requires NTFS or ReFS; use the release page on this drive."
            QT_TRID_NOOP("gamehq.error.update.preflight.filesystem_unsupported"),
            "Automatic updating currently requires NTFS or ReFS; use the release page on this drive.");
        return false;
    }
    if (!QDir().mkpath(update)) {
        error = NativeText::get(
            //: Update preflight filesystem failure shown before downloading or installing.
            //% "GameHQ cannot create its update staging directory here."
            QT_TRID_NOOP("gamehq.error.update.preflight.staging_create_failed"),
            "GameHQ cannot create its update staging directory here.");
        return false;
    }
    const QString probePath = QDir(update).filePath(QStringLiteral("preflight.write-test"));
    QSaveFile probe(probePath);
    if (!probe.open(QIODevice::WriteOnly) || probe.write("ok", 2) != 2 || !probe.commit()) {
        QFile::remove(probePath);
        error = NativeText::get(
            //: Update preflight filesystem failure shown before downloading or installing.
            //% "GameHQ cannot safely write update files in this installation."
            QT_TRID_NOOP("gamehq.error.update.preflight.write_failed"),
            "GameHQ cannot safely write update files in this installation.");
        return false;
    }
    QFile::remove(probePath);

    quint64 programBytes = 0;
    const QStringList owned = { QStringLiteral("GameHQ.exe"), QStringLiteral("GameHQUpdater.exe"),
        QStringLiteral("app"), QStringLiteral("README.txt"), QStringLiteral("LICENSE.txt"),
        QStringLiteral("THIRD_PARTY_NOTICES.md"), QStringLiteral("licenses") };
    for (const QString &name : owned) {
        const QFileInfo item(QDir(root).filePath(name));
        if (item.isFile()) {
            programBytes += static_cast<quint64>(item.size());
        } else if (item.isDir()) {
            QDirIterator files(item.absoluteFilePath(), QDir::Files | QDir::NoSymLinks,
                               QDirIterator::Subdirectories);
            while (files.hasNext()) {
                files.next();
                programBytes += static_cast<quint64>(files.fileInfo().size());
            }
        }
    }
    const quint64 zipBytes = static_cast<quint64>(qMax<qint64>(downloadBytes, 0));
    const quint64 required = zipBytes + qMax<quint64>(zipBytes * 4, 64ULL * 1024 * 1024)
        + programBytes + 64ULL * 1024 * 1024;
    if (storage.bytesAvailable() < 0
        || static_cast<quint64>(storage.bytesAvailable()) < required) {
        error = NativeText::get(
            //: Update preflight storage failure shown before downloading or installing.
            //% "There is not enough free space for download, staging and rollback backup."
            QT_TRID_NOOP("gamehq.error.update.preflight.disk_space_insufficient"),
            "There is not enough free space for download, staging and rollback backup.");
        return false;
    }
    return true;
}
}
