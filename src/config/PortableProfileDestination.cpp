#include "config/PortableProfileDestination.h"
#include "localization/NativeText.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QUuid>

namespace PortableProfileDestination
{
const QString kReleaseTrustStateFile = QStringLiteral("release-trust-state.json");

bool readConfig(const QString& path, QJsonObject& object, QString& error)
{
    QFile file(path);
    if (!file.exists()) {
        object = {};
        return true;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        error = NativeText::get(
            //: Portable-profile import configuration failure; keep config.json unchanged.
            //% "Cannot read the portable config.json."
            QT_TRID_NOOP("gamehq.error.portable_import.config_read_failed"),
            "Cannot read the portable config.json.");
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        error = NativeText::get(
            //: Portable-profile import configuration failure; keep config.json unchanged.
            //% "The portable config.json is malformed."
            QT_TRID_NOOP("gamehq.error.portable_import.config_malformed"),
            "The portable config.json is malformed.");
        return false;
    }
    object = document.object();
    return true;
}

// ConfigManager keeps an unreadable settings file as
// config.json.corrupt-<stamp>[-n].json. It is the user's, so it is kept.
bool isQuarantinedConfig(const QString& fileName)
{
    return fileName.startsWith(QStringLiteral("config.json.corrupt-"))
        && fileName.endsWith(QStringLiteral(".json"));
}

namespace
{
// True when share/ holds anything but empty files or empty JSON containers.
bool shareHoldsUserData(const QString& shareRoot)
{
    QDirIterator it(shareRoot, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden
                                   | QDir::System, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo info(it.next());
        if (info.isSymLink())
            return true;
        if (info.isDir())
            continue;
        if (info.size() == 0)
            continue;
        QFile file(info.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly))
            return true;
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
        const bool empty = (document.isObject() && document.object().isEmpty())
            || (document.isArray() && document.array().isEmpty());
        if (!empty)
            return true;
    }
    return false;
}

bool destinationEntriesAreDisposable(const QDir& directory, QString& error)
{
    // GameHQ refills these itself from the captures and the database, so
    // whatever they hold is a cache the import may replace.
    const QSet<QString> regenerableDirectories = {
        QStringLiteral("logs"), QStringLiteral("thumbnails"), QStringLiteral("game-icons"),
        QStringLiteral("replay-cache"), QStringLiteral("release-notes-cache")
    };
    // Per-run state that means nothing to another profile: the crash marker
    // of an earlier session and the journal of .part files it reserved.
    const QSet<QString> disposableFiles = {
        QStringLiteral("session.marker"), QStringLiteral("pending-captures.journal")
    };
    // Nothing seeds sound-packs — every file in it was put there by the user,
    // and the import writes into that same folder. Allowing the directory
    // without looking inside it is how custom sounds got overwritten.
    const QSet<QString> mustBeEmptyDirectories = { QStringLiteral("sound-packs") };
    // release-trust-state.json is anti-rollback state, not a cache: it is
    // allowed here and carried into the imported profile (see
    // stageReleaseTrustState), never dropped.
    const QSet<QString> allowedFiles = {
        QStringLiteral("config.json"), QStringLiteral("gamehq.db"),
        QStringLiteral("import-evidence.json"), kReleaseTrustStateFile
    };
    for (const QFileInfo& entry : directory.entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries)) {
        if (entry.isSymLink()) {
            error = NativeText::get(
                        //: Portable-profile import destination safety failure; %1 is an unchanged path.
                        //% "The installed profile contains a symbolic link or junction: %1."
                        QT_TRID_NOOP("gamehq.error.portable_import.destination_contains_link"),
                        "The installed profile contains a symbolic link or junction: %1.")
                .arg(entry.fileName());
            return false;
        }
        if (entry.isDir() && mustBeEmptyDirectories.contains(entry.fileName())) {
            if (!QDir(entry.absoluteFilePath()).isEmpty(QDir::NoDotAndDotDot | QDir::AllEntries)) {
                error = NativeText::get(
                            //: Portable-profile import destination validation failure; %1 is an unchanged file name.
                            //% "The installed profile already has its own %1."
                            QT_TRID_NOOP("gamehq.error.portable_import.destination_file_exists"),
                            "The installed profile already has its own %1.")
                    .arg(entry.fileName());
                return false;
            }
            continue;
        }
        if ((entry.isDir() && regenerableDirectories.contains(entry.fileName()))
            || (entry.isFile() && allowedFiles.contains(entry.fileName()))
            || (entry.isFile() && disposableFiles.contains(entry.fileName()))
            || (entry.isFile() && isQuarantinedConfig(entry.fileName())))
            continue;
        // share/ is created at startup, but what it holds (webhooks, provider
        // settings) is the user's. Only an empty or content-free share/ goes.
        if (entry.isDir() && entry.fileName() == QStringLiteral("share")) {
            if (!shareHoldsUserData(entry.absoluteFilePath()))
                continue;
            error = NativeText::get(
                        //% "The installed profile already has its own %1."
                        QT_TRID_NOOP("gamehq.error.portable_import.destination_file_exists"),
                        "The installed profile already has its own %1.")
                .arg(entry.fileName());
            return false;
        }
        error = NativeText::get(
            //: Portable-profile import destination validation failure; %1 is an unchanged file name.
            //% "The installed profile contains unsupported data: %1."
            QT_TRID_NOOP("gamehq.error.portable_import.destination_data_unsupported"),
            "The installed profile contains unsupported data: %1.").arg(entry.fileName());
        return false;
    }
    return true;
}

bool destinationConfigIsDefault(const QString& configPath, QString& error)
{
    if (QFileInfo::exists(configPath)) {
        QJsonObject config;
        if (!readConfig(configPath, config, error))
            return false;
        for (auto it = config.constBegin(); it != config.constEnd(); ++it) {
            // A first launch necessarily records window/category state and may
            // record internal update metadata before the user reaches Import.
            // Neither represents library/profile content and both are replaced.
            if (!it.key().startsWith(QStringLiteral("ui."))
                && !it.key().startsWith(QStringLiteral("internal."))) {
                error = NativeText::get(
                    //: Portable-profile import destination validation failure.
                    //% "The installed profile has non-default configuration."
                    QT_TRID_NOOP("gamehq.error.portable_import.destination_config_not_default"),
                    "The installed profile has non-default configuration.");
                return false;
            }
        }
    }
    return true;
}

bool destinationDatabaseIsEmpty(const QString& databasePath, QString& error)
{
    if (!QFileInfo::exists(databasePath))
        return true;
    const QString connection = QStringLiteral("destination-empty-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    bool empty = true;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(databasePath);
        if (!db.open()) {
            error = NativeText::get(
                //: Portable-profile import destination database failure.
                //% "The installed database cannot be inspected."
                QT_TRID_NOOP("gamehq.error.portable_import.destination_database_inspection_failed"),
                "The installed database cannot be inspected.");
            empty = false;
        } else {
            // Every table the database actually has, not a fixed list: a table
            // a newer schema adds would otherwise carry the user's data
            // straight past this check and be overwritten.
            //
            // Two are exempt because a first launch fills them on its own:
            // `settings` holds internal.* sentinels written by the startup
            // repair, and `bindings` is the legacy table seeded with the
            // built-in defaults (the editor writes `binding_overrides`, which
            // is checked like everything else).
            for (const QString& table : db.tables()) {
                if (table.startsWith(QStringLiteral("sqlite_"), Qt::CaseInsensitive)
                    || table == QStringLiteral("bindings"))
                    continue;
                if (table == QStringLiteral("settings")) {
                    QSqlQuery keys(db);
                    if (!keys.exec(QStringLiteral("SELECT key FROM settings"))) {
                        error = NativeText::get(
                            //% "The installed database cannot be inspected."
                            QT_TRID_NOOP("gamehq.error.portable_import.destination_database_inspection_failed"),
                            "The installed database cannot be inspected.");
                        empty = false;
                        break;
                    }
                    while (keys.next()) {
                        if (keys.value(0).toString().startsWith(QStringLiteral("internal.")))
                            continue;
                        error = NativeText::get(
                            //: Portable-profile import destination validation failure.
                            //% "The installed profile is not empty."
                            QT_TRID_NOOP("gamehq.error.portable_import.destination_not_empty"),
                            "The installed profile is not empty.");
                        empty = false;
                        break;
                    }
                    if (!empty)
                        break;
                    continue;
                }
                QSqlQuery query(db);
                if (!query.exec(QStringLiteral("SELECT 1 FROM \"%1\" LIMIT 1").arg(table))
                    || query.next()) {
                    error = NativeText::get(
                        //% "The installed profile is not empty."
                        QT_TRID_NOOP("gamehq.error.portable_import.destination_not_empty"),
                        "The installed profile is not empty.");
                    empty = false;
                    break;
                }
            }
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connection);
    return empty;
}
}

bool destinationIsEmpty(const QString& root, QString& error)
{
    const QFileInfo rootInfo(root);
    if (rootInfo.exists() && rootInfo.isSymLink()) {
        error = NativeText::get(
            //: Portable-profile import destination safety failure.
            //% "The installed profile root must not be a symbolic link or junction."
            QT_TRID_NOOP("gamehq.error.portable_import.destination_root_link"),
            "The installed profile root must not be a symbolic link or junction.");
        return false;
    }
    QDir directory(root);
    if (!directory.exists())
        return true;

    return destinationEntriesAreDisposable(directory, error)
        && destinationConfigIsDefault(directory.filePath(QStringLiteral("config.json")), error)
        && destinationDatabaseIsEmpty(directory.filePath(QStringLiteral("gamehq.db")), error);
}
}
