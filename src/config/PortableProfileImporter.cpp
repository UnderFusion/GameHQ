#include "config/PortableProfileImporter.h"
#include "config/ConfigKeys.h"
#include "config/PortableProfileDestination.h"
#include "core/DatabaseSchema.h"
#include <QDebug>
#include <QDirIterator>
#include "security/ReleaseTrust.h"
#include "localization/NativeText.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

namespace
{
using PortableProfileDestination::destinationIsEmpty;
using PortableProfileDestination::isQuarantinedConfig;
using PortableProfileDestination::kReleaseTrustStateFile;
using PortableProfileDestination::readConfig;

QString databaseOperationError(const QString &detail)
{
    return NativeText::get(
        //: Portable-profile import database failure; %1 is the unchanged database detail.
        //% "A portable-profile database operation failed: %1"
        QT_TRID_NOOP("gamehq.error.portable_import.database_operation_failed"),
        "A portable-profile database operation failed: %1").arg(detail);
}

QString normalizedAbsolute(const QString& path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool isWithin(const QString& root, const QString& path)
{
    const QString relative = QDir(root).relativeFilePath(path);
    return relative == QStringLiteral(".")
        || (relative != QStringLiteral("..")
            && !relative.startsWith(QStringLiteral("../"))
            && !QDir::isAbsolutePath(relative));
}

// SQLite keeps committed WAL pages and rollback-journal recovery state in
// sidecar files named after the database. Copying only gamehq.db would drop a
// committed WAL row or import pages a hot journal still protects, so a
// portable library is only safe to import when it has no sidecars.
const QStringList& sqliteSidecarSuffixes()
{
    static const QStringList kSuffixes{QStringLiteral("-wal"), QStringLiteral("-shm"),
                                       QStringLiteral("-journal")};
    return kSuffixes;
}

bool hasSqliteSidecars(const QString& databasePath)
{
    for (const QString& suffix : sqliteSidecarSuffixes()) {
        if (QFileInfo::exists(databasePath + suffix))
            return true;
    }
    return false;
}

bool validateExistingCanonicalPath(const QString& root, const QString& path, QString& error)
{
    QFileInfo rootInfo(root);
    const QString canonicalRoot = rootInfo.canonicalFilePath();
    if (canonicalRoot.isEmpty()) {
        error = NativeText::get(
            //: Portable-profile import validation failure shown in the native startup dialog.
            //% "The portable package root cannot be canonicalized."
            QT_TRID_NOOP("gamehq.error.portable_import.package_root_canonicalize_failed"),
            "The portable package root cannot be canonicalized.");
        return false;
    }

    QFileInfo candidate(path);
    while (!candidate.exists()) {
        const QString parent = candidate.absolutePath();
        if (parent == candidate.absoluteFilePath())
            break;
        candidate.setFile(parent);
    }
    const QString canonicalCandidate = candidate.canonicalFilePath();
    if (canonicalCandidate.isEmpty() || !isWithin(canonicalRoot, canonicalCandidate)) {
        error = NativeText::get(
            //: Portable-profile import path validation failure shown in the native startup dialog.
            //% "A portable path escapes the selected package root."
            QT_TRID_NOOP("gamehq.error.portable_import.path_escapes_package"),
            "A portable path escapes the selected package root.");
        return false;
    }
    return true;
}

bool resolvePortablePath(const QString& value, const QString& sourceRoot,
                         QString& resolved, QString& error)
{
    const QString clean = QDir::fromNativeSeparators(value.trimmed());
    if (clean.isEmpty()) {
        resolved.clear();
        return true;
    }
    if (!clean.startsWith(QStringLiteral("portable:/"), Qt::CaseInsensitive)) {
        if (QDir::isRelativePath(clean)) {
            error = NativeText::get(
                //: Portable-profile import path validation failure; keep portable:/ unchanged.
                //% "Imported paths must be absolute or use portable:/."
                QT_TRID_NOOP("gamehq.error.portable_import.path_scheme_required"),
                "Imported paths must be absolute or use portable:/.");
            return false;
        }
        resolved = QDir::cleanPath(clean);
        return true;
    }

    const QString relative = clean.mid(10);
    if (relative.isEmpty() || QDir::isAbsolutePath(relative)) {
        error = NativeText::get(
            //: Portable-profile import path validation failure; keep portable:/ unchanged.
            //% "A portable:/ path is empty or absolute."
            QT_TRID_NOOP("gamehq.error.portable_import.path_invalid"),
            "A portable:/ path is empty or absolute.");
        return false;
    }
    const QString candidate = QDir::cleanPath(sourceRoot + QLatin1Char('/') + relative);
    if (!isWithin(sourceRoot, candidate)
        || !validateExistingCanonicalPath(sourceRoot, candidate, error)) {
        if (error.isEmpty())
            error = NativeText::get(
                //: Portable-profile import path validation failure; keep portable:/ unchanged.
                //% "A portable:/ path escapes the selected package root."
                QT_TRID_NOOP("gamehq.error.portable_import.portable_path_escapes_package"),
                "A portable:/ path escapes the selected package root.");
        return false;
    }
    resolved = candidate;
    return true;
}

bool containsPortableString(const QJsonValue& value)
{
    if (value.isString())
        return QDir::fromNativeSeparators(value.toString().trimmed())
            .startsWith(QStringLiteral("portable:/"), Qt::CaseInsensitive);
    if (value.isArray()) {
        for (const QJsonValue& child : value.toArray())
            if (containsPortableString(child))
                return true;
    }
    if (value.isObject()) {
        for (const QJsonValue& child : value.toObject())
            if (containsPortableString(child))
                return true;
    }
    return false;
}

QByteArray sha256File(const QString& path, QString& error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = NativeText::get(
            //: Portable-profile import filesystem failure; %1 is an unchanged file name.
            //% "Cannot read %1 for source verification."
            QT_TRID_NOOP("gamehq.error.portable_import.source_read_failed"),
            "Cannot read %1 for source verification.").arg(QFileInfo(path).fileName());
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) {
        error = NativeText::get(
            //: Portable-profile import integrity failure; %1 is an unchanged file name.
            //% "Cannot hash %1."
            QT_TRID_NOOP("gamehq.error.portable_import.hash_failed"),
            "Cannot hash %1.").arg(QFileInfo(path).fileName());
        return {};
    }
    return hash.result();
}

bool writeJson(const QString& path, const QJsonObject& object, QString& error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        error = NativeText::get(
            //: Portable-profile import filesystem failure; %1 is an unchanged file name.
            //% "Cannot stage %1."
            QT_TRID_NOOP("gamehq.error.portable_import.stage_file_failed"),
            "Cannot stage %1.").arg(QFileInfo(path).fileName());
        return false;
    }
    const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Indented);
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        error = NativeText::get(
            //: Portable-profile import filesystem failure; %1 is an unchanged file name.
            //% "Cannot commit staged file %1."
            QT_TRID_NOOP("gamehq.error.portable_import.commit_staged_file_failed"),
            "Cannot commit staged file %1.").arg(QFileInfo(path).fileName());
        return false;
    }
    return true;
}

QString transactionPathFor(const QString& destinationRoot)
{
    const QFileInfo destination(destinationRoot);
    return QDir(destination.absolutePath()).filePath(
        QStringLiteral(".%1.import-transaction.json").arg(destination.fileName()));
}

bool removeTree(const QString& path, QString& error)
{
    if (!QFileInfo::exists(path) || QDir(path).removeRecursively())
        return true;
    error = NativeText::get(
        //: Portable-profile import recovery filesystem failure.
        //% "Portable-import recovery could not remove a transaction directory."
        QT_TRID_NOOP("gamehq.error.portable_import.recovery_remove_directory_failed"),
        "Portable-import recovery could not remove a transaction directory.");
    return false;
}

bool failAt(PortableProfileImporter::FailurePoint actual,
            PortableProfileImporter::FailurePoint requested, QString& error)
{
    if (actual != requested)
        return false;
    error = QStringLiteral("Injected portable-import failure.");
    return true;
}

// A transaction is inactive while it inspects an earlier journal. Only a
// successful first journal write arms rollback. All transitions run under
// the caller's destination lock, including the destructor on early returns.
class ImportTransaction
{
    using FailurePoint = PortableProfileImporter::FailurePoint;
    using Result = PortableProfileImporter::Result;
    Q_DISABLE_COPY_MOVE(ImportTransaction)

public:
    ImportTransaction(const QString& root, QString& detail)
        : destinationRoot(root),
          parent(QFileInfo(root).absolutePath()),
          transactionPath(transactionPathFor(root)),
          stagePrefix(QStringLiteral(".%1.import-stage-").arg(QFileInfo(root).fileName())),
          backupPrefix(QStringLiteral(".%1.import-backup-").arg(QFileInfo(root).fileName())),
          error(detail)
    {}

    ~ImportTransaction();
    bool recover(Result& result);
    bool begin();
    const QString& stagingDirectory() const { return stageRoot; }
    bool publish(Result& result, FailurePoint failurePoint);

private:
    // The in-memory state advances immediately after a rename. The journal
    // can lag it by one write if the process stops between those operations.
    enum class State { Inactive, Staging, BackedUp, Published };
    static inline const QString staging = QStringLiteral("staging");
    static inline const QString backedUp = QStringLiteral("destination-backed-up");
    static inline const QString restoring = QStringLiteral("restoring");
    static inline const QString published = QStringLiteral("published");

    bool record(const QString& phase, QString& detail) const;
    bool readEvidence(Result& result) const;
    bool restoreBackup(bool alreadyRestoring, QString& detail) const;
    bool rollback(QString& detail) const;

    const QString destinationRoot;
    const QDir parent;
    const QString transactionPath;
    const QString stagePrefix;
    const QString backupPrefix;
    QString& error;
    QString stageRoot;
    QString backupRoot;
    bool destinationExisted = false;
    State state = State::Inactive;
};

bool ImportTransaction::record(const QString& phase, QString& detail) const
{
    return writeJson(transactionPath, QJsonObject {
        { QStringLiteral("schemaVersion"), 1 },
        { QStringLiteral("phase"), phase },
        { QStringLiteral("stageName"), QFileInfo(stageRoot).fileName() },
        { QStringLiteral("backupName"), QFileInfo(backupRoot).fileName() },
        { QStringLiteral("destinationExisted"), destinationExisted }
    }, detail);
}

bool ImportTransaction::readEvidence(Result& result) const
{
    QFile evidenceFile(QDir(destinationRoot).filePath(QStringLiteral("import-evidence.json")));
    if (!evidenceFile.open(QIODevice::ReadOnly))
        return false;
    QJsonParseError evidenceError{};
    const QJsonDocument evidenceDocument
        = QJsonDocument::fromJson(evidenceFile.readAll(), &evidenceError);
    if (evidenceError.error != QJsonParseError::NoError || !evidenceDocument.isObject())
        return false;
    const QJsonObject evidence = evidenceDocument.object();
    if (evidence.value(QStringLiteral("schemaVersion")).toInt() != 1
        || evidence.value(QStringLiteral("stageName")).toString() != QFileInfo(stageRoot).fileName())
        return false;
    result.evidencePath = evidenceFile.fileName();
    result.captures = evidence.value(QStringLiteral("captures")).toInt();
    result.games = evidence.value(QStringLiteral("games")).toInt();
    result.watchedFolders = evidence.value(QStringLiteral("watchedFolders")).toInt();
    result.copiedSounds = evidence.value(QStringLiteral("copiedSounds")).toInt();
    return true;
}

bool ImportTransaction::restoreBackup(bool alreadyRestoring, QString& detail) const
{
    // Never rename over a profile created since the interrupted import.
    if (!QFileInfo::exists(destinationRoot)) {
        if (!alreadyRestoring && !record(restoring, detail))
            return false;
        if (QDir().rename(backupRoot, destinationRoot))
            return true;
    }
    detail = NativeText::get(
        //: Portable-profile import recovery failure.
        //% "The interrupted portable import could not restore its destination backup."
        QT_TRID_NOOP("gamehq.error.portable_import.destination_restore_failed"),
        "The interrupted portable import could not restore its destination backup.");
    return false;
}

bool ImportTransaction::recover(Result& result)
{
    if (!QFileInfo::exists(transactionPath))
        return true;

    QFile file(transactionPath);
    if (!file.open(QIODevice::ReadOnly)) {
        error = NativeText::get(
            //: Portable-profile import recovery failure.
            //% "The interrupted portable-import journal cannot be read."
            QT_TRID_NOOP("gamehq.error.portable_import.journal_read_failed"),
            "The interrupted portable-import journal cannot be read.");
        return false;
    }
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    file.close();
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        error = NativeText::get(
            //: Portable-profile import recovery failure.
            //% "The interrupted portable-import journal is malformed."
            QT_TRID_NOOP("gamehq.error.portable_import.journal_malformed"),
            "The interrupted portable-import journal is malformed.");
        return false;
    }
    const QJsonObject journal = document.object();
    const QString stageName = journal.value(QStringLiteral("stageName")).toString();
    const QString backupName = journal.value(QStringLiteral("backupName")).toString();
    const QString phase = journal.value(QStringLiteral("phase")).toString();
    const QJsonValue destinationExistedValue = journal.value(QStringLiteral("destinationExisted"));
    if (journal.value(QStringLiteral("schemaVersion")).toInt() != 1
        || QFileInfo(stageName).fileName() != stageName || !stageName.startsWith(stagePrefix)
        || QFileInfo(backupName).fileName() != backupName || !backupName.startsWith(backupPrefix)
        || (phase != staging
            && phase != backedUp
            && phase != restoring
            && phase != published)
        || (!destinationExistedValue.isUndefined() && !destinationExistedValue.isBool())) {
        error = NativeText::get(
            //: Portable-profile import recovery failure.
            //% "The interrupted portable-import journal is invalid."
            QT_TRID_NOOP("gamehq.error.portable_import.journal_invalid"),
            "The interrupted portable-import journal is invalid.");
        return false;
    }

    // Legacy journals lack this flag. Preserve the conservative assumption
    // that a missing backup may contain the only copy of the old profile.
    destinationExisted = destinationExistedValue.toBool(true);
    stageRoot = parent.filePath(stageName);
    backupRoot = parent.filePath(backupName);
    const bool destinationExists = QFileInfo::exists(destinationRoot);
    const bool backupExists = QFileInfo::exists(backupRoot);
    const bool stageExists = QFileInfo::exists(stageRoot);

    // A rename can finish before the published marker. Require this exact
    // stage's evidence even when the marker was already written.
    // A restore marker supersedes any evidence left by the attempted publish.
    const bool verified = phase != restoring && destinationExists && (phase == published || !stageExists)
        && readEvidence(result);
    if (phase == published || verified) {
        if (!verified) {
            error = NativeText::get(
                //: Portable-profile import recovery failure.
                //% "The published portable-import destination is missing."
                QT_TRID_NOOP("gamehq.error.portable_import.published_destination_missing"),
                "The published portable-import destination is missing.");
            return false;
        }
        if (phase != published && !record(published, error))
            return false;
        if (!removeTree(backupRoot, error))
            return false;
    } else if (backupExists) {
        if (!restoreBackup(phase == restoring, error))
            return false;
    } else if (phase == backedUp || (!destinationExists && (phase != staging || destinationExisted))) {
        // A restoring journal with only the destination left means the
        // restore already finished. A first installation had no backup.
        error = NativeText::get(
            //: Portable-profile import recovery failure.
            //% "The interrupted portable-import backup is missing."
            QT_TRID_NOOP("gamehq.error.portable_import.backup_missing"),
            "The interrupted portable-import backup is missing.");
        return false;
    }

    if (!removeTree(stageRoot, error))
        return false;
    if (!QFile::remove(transactionPath) && QFileInfo::exists(transactionPath)) {
        error = NativeText::get(
            //: Portable-profile import recovery filesystem failure.
            //% "The recovered portable-import journal could not be removed."
            QT_TRID_NOOP("gamehq.error.portable_import.journal_remove_failed"),
            "The recovered portable-import journal could not be removed.");
        return false;
    }
    return true;
}

bool ImportTransaction::begin()
{
    const QString suffix = QUuid::createUuid().toString(QUuid::Id128);
    stageRoot = parent.filePath(stagePrefix + suffix);
    backupRoot = parent.filePath(backupPrefix + suffix);
    if (!QDir().mkpath(stageRoot)) {
        error = NativeText::get(
            //: Portable-profile import filesystem failure.
            //% "The import staging directory cannot be created."
            QT_TRID_NOOP("gamehq.error.portable_import.staging_directory_failed"),
            "The import staging directory cannot be created.");
        return false;
    }
    destinationExisted = QFileInfo::exists(destinationRoot);
    if (!record(staging, error)) {
        removeTree(stageRoot, error);
        return false;
    }
    state = State::Staging;
    return true;
}

bool ImportTransaction::publish(Result& result, FailurePoint failurePoint)
{
    QJsonObject evidence {
        { QStringLiteral("schemaVersion"), 1 },
        { QStringLiteral("stageName"), QFileInfo(stageRoot).fileName() },
        { QStringLiteral("completedAtUtc"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate) },
        { QStringLiteral("sourceProfileUnchanged"), true },
        { QStringLiteral("captures"), result.captures },
        { QStringLiteral("games"), result.games },
        { QStringLiteral("watchedFolders"), result.watchedFolders },
        { QStringLiteral("copiedSounds"), result.copiedSounds }
    };
    if (!writeJson(stageRoot + QStringLiteral("/import-evidence.json"), evidence, error)
        || failAt(FailurePoint::BeforePublish, failurePoint, error)) {
        return false;
    }

    if (failurePoint == FailurePoint::InterruptBeforeDestinationBackup) {
        state = State::Inactive;
        error = QStringLiteral("Injected hard interruption before destination backup.");
        return false;
    }
    // Staging may have taken a while. Never replace a new profile that
    // appeared after the initial destination check.
    if (!destinationIsEmpty(destinationRoot, error))
        return false;
    if (destinationExisted) {
        if (!QDir().rename(destinationRoot, backupRoot)) {
            error = NativeText::get(
                //: Portable-profile import destination backup failure.
                //% "The empty installed profile cannot be backed up for import."
                QT_TRID_NOOP("gamehq.error.portable_import.destination_backup_failed"),
                "The empty installed profile cannot be backed up for import.");
            return false;
        }
        state = State::BackedUp;
        if (!record(backedUp, error)) {
            return false;
        }
    }
    if (failurePoint == FailurePoint::InterruptAfterDestinationBackup) {
        state = State::Inactive;
        error = QStringLiteral("Injected hard interruption after destination backup.");
        return false;
    }
    if (failAt(FailurePoint::AfterDestinationBackup, failurePoint, error)) {
        return false;
    }
    if (QFileInfo::exists(destinationRoot) || !QDir().rename(stageRoot, destinationRoot)) {
        error = NativeText::get(
            //: Portable-profile import publish failure.
            //% "The staged profile cannot be published."
            QT_TRID_NOOP("gamehq.error.portable_import.publish_failed"),
            "The staged profile cannot be published.");
        return false;
    }
    state = State::Published;
    if (failurePoint == FailurePoint::InterruptAfterPublish) {
        state = State::Inactive;
        error = QStringLiteral("Injected hard interruption after publish.");
        return false;
    }
    if (failAt(FailurePoint::AfterPublish, failurePoint, error)) {
        return false;
    }
    if (!record(published, error)) {
        return false;
    }
    state = State::Inactive;
    result.evidencePath = destinationRoot + QStringLiteral("/import-evidence.json");
    // The import is published and complete. A backup that cannot be removed
    // now is only clutter: the journal stays in its "published" phase, so the
    // next start's recovery removes it.
    QString cleanupError;
    if (destinationExisted && !removeTree(backupRoot, cleanupError)) {
        result.warning = cleanupError;
        qWarning() << "Portable import: published, but the old profile backup could not be removed:"
                   << cleanupError;
        return true;
    }
    QFile::remove(transactionPath);
    return true;
}

bool ImportTransaction::rollback(QString& detail) const
{
    const bool needsBackup = state == State::BackedUp
        || (state == State::Published && destinationExisted);
    if (needsBackup && !QFileInfo::exists(backupRoot)) {
        detail = NativeText::get(
            //: Portable-profile import recovery failure.
            //% "The interrupted portable-import backup is missing."
            QT_TRID_NOOP("gamehq.error.portable_import.backup_missing"),
            "The interrupted portable-import backup is missing.");
        return false;
    }
    if (state == State::Published && QFileInfo::exists(destinationRoot)) {
        // Undo only the verified rename. Moving it back under the stage
        // name leaves a recoverable journal even if cleanup is interrupted.
        Result ignored;
        if (!readEvidence(ignored) || QFileInfo::exists(stageRoot)
            || !QDir().rename(destinationRoot, stageRoot)) {
            detail = NativeText::get(
                //: Portable-profile import rollback failure.
                //% "The installed profile backup could not be restored."
                QT_TRID_NOOP("gamehq.error.portable_import.rollback_restore_failed"),
                "The installed profile backup could not be restored.");
            return false;
        }
    }
    if (needsBackup && !restoreBackup(false, detail))
        return false;
    if (!removeTree(stageRoot, detail))
        return false;
    QFile::remove(transactionPath);
    return true;
}

ImportTransaction::~ImportTransaction()
{
    if (state == State::Inactive)
        return;
    QString rollbackError;
    if (!rollback(rollbackError))
        error = NativeText::get(
                    //: Portable-profile import compound failure; %1 is the original error and %2 is the unchanged rollback detail.
                    //% "%1 Recovery required: %2"
                    QT_TRID_NOOP("gamehq.error.portable_import.recovery_required"),
                    "%1 Recovery required: %2")
                    .arg(error, rollbackError);
}

bool rewriteConfig(QJsonObject& config, const QString& sourceRoot, QString& error)
{
    // Logs are not imported, and the installed copy must not write into the
    // portable copy's diagnostics folder.
    config.remove(ConfigKeys::StorageLogsRoot);
    const QStringList pathKeys = {
        QStringLiteral("storage.screenshots_root"),
        QStringLiteral("storage.clips_root")
    };
    for (const QString& key : pathKeys) {
        if (!config.contains(key))
            continue;
        if (!config.value(key).isString()) {
            error = NativeText::get(
                //: Portable-profile import configuration failure; %1 is an unchanged persisted key.
                //% "%1 must be a string."
                QT_TRID_NOOP("gamehq.error.portable_import.config_value_not_string"),
                "%1 must be a string.").arg(key);
            return false;
        }
        QString resolved;
        if (!resolvePortablePath(config.value(key).toString(), sourceRoot, resolved, error))
            return false;
        config.insert(key, resolved);
    }

    const QString historyKey = QStringLiteral("internal.capture_root_history");
    QJsonArray rewrittenHistory;
    QSet<QString> seen;
    if (config.contains(historyKey)) {
        if (!config.value(historyKey).isArray()) {
            error = NativeText::get(
                //: Portable-profile import configuration failure; %1 is an unchanged persisted key.
                //% "%1 must be an array."
                QT_TRID_NOOP("gamehq.error.portable_import.config_value_not_array"),
                "%1 must be an array.").arg(historyKey);
            return false;
        }
        for (const QJsonValue& entry : config.value(historyKey).toArray()) {
            if (!entry.isString()) {
                error = NativeText::get(
                    //: Portable-profile import configuration validation failure.
                    //% "Capture-root history contains a non-string value."
                    QT_TRID_NOOP("gamehq.error.portable_import.capture_history_value_invalid"),
                    "Capture-root history contains a non-string value.");
                return false;
            }
            QString resolved;
            if (!resolvePortablePath(entry.toString(), sourceRoot, resolved, error))
                return false;
            if (resolved.isEmpty())
                continue;
            const QString folded = resolved.toCaseFolded();
            if (!seen.contains(folded)) {
                seen.insert(folded);
                rewrittenHistory.append(resolved);
            }
        }
    }
    const QString oldCaptures = QDir::cleanPath(sourceRoot + QStringLiteral("/Captures"));
    if (!seen.contains(oldCaptures.toCaseFolded()))
        rewrittenHistory.append(oldCaptures);
    config.insert(historyKey, rewrittenHistory);

    for (auto it = config.constBegin(); it != config.constEnd(); ++it) {
        if (containsPortableString(it.value())) {
            error = NativeText::get(
                //: Portable-profile import configuration failure; %1 is an unchanged persisted key.
                //% "Unsupported portable path in config key %1."
                QT_TRID_NOOP("gamehq.error.portable_import.config_path_unsupported"),
                "Unsupported portable path in config key %1.").arg(it.key());
            return false;
        }
    }
    return true;
}

// Files that belong to the installed profile and survive the import as they
// are: quarantined settings copies.
QStringList keptDestinationFiles(const QString& root)
{
    QStringList kept;
    for (const QFileInfo& entry : QDir(root).entryInfoList(QDir::Files | QDir::Hidden)) {
        if (isQuarantinedConfig(entry.fileName()))
            kept.append(entry.fileName());
    }
    return kept;
}

// The imported profile keeps whichever anti-rollback state is stricter: the
// higher release sequence of the installed and the portable profile. An
// unreadable state file fails the import instead of being replaced.
bool stageReleaseTrustState(const QString& destinationRoot, const QString& sourceDataRoot,
                            const QString& stageRoot, QString& error)
{
    const QString candidates[] = { destinationRoot + QLatin1Char('/') + kReleaseTrustStateFile,
                                   sourceDataRoot + QLatin1Char('/') + kReleaseTrustStateFile };
    QString chosen;
    std::uint64_t highest = 0;
    for (const QString& path : candidates) {
        if (!QFileInfo::exists(path))
            continue;
        release_trust::SequenceState state;
        std::string loadError;
        if (!release_trust::loadSequenceState(path.toStdWString(), state, loadError)) {
            // Existing messages: no new translatable text for a rare failure.
            error = path.startsWith(destinationRoot)
                ? NativeText::get(
                      //% "The installed profile contains unsupported data: %1."
                      QT_TRID_NOOP("gamehq.error.portable_import.destination_data_unsupported"),
                      "The installed profile contains unsupported data: %1.")
                      .arg(kReleaseTrustStateFile)
                : NativeText::get(
                      //% "Cannot read %1 for source verification."
                      QT_TRID_NOOP("gamehq.error.portable_import.source_read_failed"),
                      "Cannot read %1 for source verification.")
                      .arg(kReleaseTrustStateFile);
            return false;
        }
        if (chosen.isEmpty() || state.highestReleaseSequence > highest) {
            chosen = path;
            highest = state.highestReleaseSequence;
        }
    }
    if (chosen.isEmpty())
        return true;
    if (!QFile::copy(chosen, stageRoot + QLatin1Char('/') + kReleaseTrustStateFile)) {
        error = NativeText::get(
                    //% "Cannot stage %1."
                    QT_TRID_NOOP("gamehq.error.portable_import.stage_file_failed"),
                    "Cannot stage %1.")
            .arg(kReleaseTrustStateFile);
        return false;
    }
    return true;
}

bool execSql(QSqlQuery& query, const QString& sql, QString& error)
{
    if (query.exec(sql))
        return true;
    error = databaseOperationError(query.lastError().text());
    return false;
}

bool rewriteColumn(QSqlDatabase& db, const QString& selectSql, const QString& updateSql,
                   const QString& sourceRoot, bool rejectPortable, int& count, QString& error)
{
    QSqlQuery select(db);
    if (!execSql(select, selectSql, error))
        return false;
    struct Row { qlonglong id; QString value; };
    QList<Row> rows;
    while (select.next())
        rows.append({ select.value(0).toLongLong(), select.value(1).toString() });
    for (const Row& row : rows) {
        const QString normalized = QDir::fromNativeSeparators(row.value.trimmed());
        if (rejectPortable && normalized.startsWith(QStringLiteral("portable:/"), Qt::CaseInsensitive)) {
            error = NativeText::get(
                //: Portable-profile import database path failure; keep portable:/ unchanged.
                //% "A game executable path incorrectly uses portable:/."
                QT_TRID_NOOP("gamehq.error.portable_import.game_path_scheme_invalid"),
                "A game executable path incorrectly uses portable:/.");
            return false;
        }
        QString resolved;
        if (!resolvePortablePath(row.value, sourceRoot, resolved, error))
            return false;
        QSqlQuery update(db);
        update.prepare(updateSql);
        update.bindValue(QStringLiteral(":value"), resolved);
        update.bindValue(QStringLiteral(":id"), row.id);
        if (!update.exec()) {
            error = databaseOperationError(update.lastError().text());
            return false;
        }
        ++count;
    }
    return true;
}

bool rewriteFolders(QSqlDatabase& db, const QString& sourceRoot, int& count, QString& error)
{
    QSqlQuery select(db);
    if (!execSql(select, QStringLiteral("SELECT id, path FROM folders ORDER BY id"), error))
        return false;
    struct Row { qlonglong id; QString value; };
    QList<Row> rows;
    while (select.next())
        rows.append({ select.value(0).toLongLong(), select.value(1).toString() });
    QSet<QString> seen;
    QList<Row> uniqueRows;
    QHash<qlonglong, QString> resolvedById;
    QList<qlonglong> duplicateIds;
    for (const Row& row : rows) {
        QString resolved;
        if (!resolvePortablePath(row.value, sourceRoot, resolved, error))
            return false;
        const QString folded = resolved.toCaseFolded();
        if (seen.contains(folded)) {
            duplicateIds.append(row.id);
        } else {
            seen.insert(folded);
            uniqueRows.append(row);
            resolvedById.insert(row.id, resolved);
            ++count;
        }
    }
    for (qlonglong id : duplicateIds) {
        QSqlQuery change(db);
        change.prepare(QStringLiteral("DELETE FROM folders WHERE id = :id"));
        change.bindValue(QStringLiteral(":id"), id);
        if (!change.exec()) {
            error = databaseOperationError(change.lastError().text());
            return false;
        }
    }
    for (const Row& row : uniqueRows) {
        QSqlQuery clear(db);
        clear.prepare(QStringLiteral("UPDATE folders SET path = :temporary WHERE id = :id"));
        clear.bindValue(QStringLiteral(":temporary"), QStringLiteral("import-pending:%1").arg(row.id));
        clear.bindValue(QStringLiteral(":id"), row.id);
        if (!clear.exec()) {
            error = databaseOperationError(clear.lastError().text());
            return false;
        }
    }
    for (const Row& row : uniqueRows) {
        QSqlQuery change(db);
        change.prepare(QStringLiteral("UPDATE folders SET path = :value WHERE id = :id"));
        change.bindValue(QStringLiteral(":value"), resolvedById.value(row.id));
        change.bindValue(QStringLiteral(":id"), row.id);
        if (!change.exec()) {
            error = databaseOperationError(change.lastError().text());
            return false;
        }
    }
    return true;
}

bool copyReferencedSounds(QSqlDatabase& db, const QString& sourceRoot,
                          const QString& stageRoot, const QString& destinationRoot,
                          int& count, QString& error)
{
    QSqlQuery select(db);
    if (!execSql(select, QStringLiteral(
        "SELECT id, sound_file FROM sound_settings WHERE sound_file IS NOT NULL AND sound_file <> ''"), error))
        return false;
    struct Row { qlonglong id; QString value; };
    QList<Row> rows;
    while (select.next())
        rows.append({ select.value(0).toLongLong(), select.value(1).toString() });
    const QString sourceSounds = QDir::cleanPath(sourceRoot + QStringLiteral("/gamehq-data/sound-packs"));
    for (const Row& row : rows) {
        QString resolved;
        if (!resolvePortablePath(row.value, sourceRoot, resolved, error))
            return false;
        QString finalValue = resolved;
        if (isWithin(sourceSounds, resolved)) {
            if (!QFileInfo(resolved).isFile()) {
                error = NativeText::get(
                    //: Portable-profile import referenced-file failure.
                    //% "A referenced portable sound file is missing."
                    QT_TRID_NOOP("gamehq.error.portable_import.sound_file_missing"),
                    "A referenced portable sound file is missing.");
                return false;
            }
            const QString relative = QDir(sourceSounds).relativeFilePath(resolved);
            const QString stagedFile = QDir::cleanPath(stageRoot + QStringLiteral("/sound-packs/") + relative);
            finalValue = QDir::cleanPath(destinationRoot + QStringLiteral("/sound-packs/") + relative);
            if (!QDir().mkpath(QFileInfo(stagedFile).absolutePath())
                || !QFile::copy(resolved, stagedFile)) {
                error = NativeText::get(
                    //: Portable-profile import referenced-file failure.
                    //% "A referenced sound file could not be staged."
                    QT_TRID_NOOP("gamehq.error.portable_import.sound_file_stage_failed"),
                    "A referenced sound file could not be staged.");
                return false;
            }
            ++count;
        }
        QSqlQuery update(db);
        update.prepare(QStringLiteral("UPDATE sound_settings SET sound_file = :value WHERE id = :id"));
        update.bindValue(QStringLiteral(":value"), finalValue);
        update.bindValue(QStringLiteral(":id"), row.id);
        if (!update.exec()) {
            error = databaseOperationError(update.lastError().text());
            return false;
        }
    }
    return true;
}

bool rewriteDatabase(const QString& databasePath, const QString& sourceRoot,
                     const QString& stageRoot, const QString& destinationRoot,
                     PortableProfileImporter::Result& result, QString& error)
{
    const QString connection = QStringLiteral("portable-import-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    bool success = false;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(databasePath);
        if (!db.open()) {
            error = NativeText::get(
                //: Portable-profile import database failure; %1 is the unchanged database detail.
                //% "The staged portable database cannot be opened: %1"
                QT_TRID_NOOP("gamehq.error.portable_import.database_open_failed"),
                "The staged portable database cannot be opened: %1").arg(db.lastError().text());
        } else {
            QSqlQuery query(db);
            if (!query.exec(QStringLiteral("PRAGMA user_version")) || !query.next()) {
                error = NativeText::get(
                    //: Portable-profile import database validation failure.
                    //% "The portable database schema cannot be read."
                    QT_TRID_NOOP("gamehq.error.portable_import.database_schema_read_failed"),
                    "The portable database schema cannot be read.");
            } else if (query.value(0).toInt() < 1 || query.value(0).toInt() > database_schema::kCurrentVersion) {
                error = NativeText::get(
                    //: Portable-profile import database validation failure.
                    //% "The portable database schema is unsupported."
                    QT_TRID_NOOP("gamehq.error.portable_import.database_schema_unsupported"),
                    "The portable database schema is unsupported.");
            } else if (!db.transaction()) {
                error = NativeText::get(
                    //: Portable-profile import database failure.
                    //% "The portable database transaction cannot begin."
                    QT_TRID_NOOP("gamehq.error.portable_import.database_transaction_failed"),
                    "The portable database transaction cannot begin.");
            } else {
                int captureCount = 0;
                int gameCount = 0;
                int folderCount = 0;
                bool ok = rewriteColumn(db,
                    QStringLiteral("SELECT id, file_path FROM captures"),
                    QStringLiteral("UPDATE captures SET file_path = :value, thumbnail_path = NULL WHERE id = :id"),
                    sourceRoot, false, captureCount, error)
                    && rewriteColumn(db,
                    QStringLiteral("SELECT id, executable_path FROM games WHERE executable_path IS NOT NULL AND executable_path <> ''"),
                    QStringLiteral("UPDATE games SET executable_path = :value, icon_path = NULL WHERE id = :id"),
                    sourceRoot, true, gameCount, error)
                    && rewriteFolders(db, sourceRoot, folderCount, error)
                    && copyReferencedSounds(db, sourceRoot, stageRoot, destinationRoot,
                                            result.copiedSounds, error);
                if (ok) {
                    QSqlQuery clear(db);
                    ok = execSql(clear, QStringLiteral("UPDATE captures SET thumbnail_path = NULL"), error)
                        && execSql(clear, QStringLiteral("UPDATE games SET icon_path = NULL"), error)
                        && execSql(clear, QStringLiteral("DELETE FROM settings WHERE key = 'internal.icon_format'"), error);
                }
                if (ok) {
                    QSqlQuery settings(db);
                    ok = execSql(settings, QStringLiteral("SELECT key, value FROM settings"), error);
                    while (ok && settings.next()) {
                        if (QDir::fromNativeSeparators(settings.value(1).toString().trimmed())
                                .startsWith(QStringLiteral("portable:/"), Qt::CaseInsensitive)) {
                            error = NativeText::get(
                                        //: Portable-profile import database failure; %1 is an unchanged persisted key.
                                        //% "Unsupported portable path in database setting %1."
                                        QT_TRID_NOOP("gamehq.error.portable_import.database_path_unsupported"),
                                        "Unsupported portable path in database setting %1.")
                                .arg(settings.value(0).toString());
                            ok = false;
                        }
                    }
                }
                if (ok && !db.commit()) {
            error = databaseOperationError(db.lastError().text());
                    ok = false;
                }
                if (!ok)
                    db.rollback();
                if (ok) {
                    QSqlQuery integrity(db);
                    ok = integrity.exec(QStringLiteral("PRAGMA integrity_check"))
                        && integrity.next() && integrity.value(0).toString() == QStringLiteral("ok");
                    if (!ok)
                        error = NativeText::get(
                            //: Portable-profile import database integrity failure.
                            //% "The staged database failed its integrity check."
                            QT_TRID_NOOP("gamehq.error.portable_import.database_integrity_failed"),
                            "The staged database failed its integrity check.");
                }
                if (ok) {
                    QSqlQuery foreignKeys(db);
                    ok = foreignKeys.exec(QStringLiteral("PRAGMA foreign_key_check"))
                        && !foreignKeys.next();
                    if (!ok)
                        error = NativeText::get(
                            //: Portable-profile import database integrity failure.
                            //% "The staged database failed its foreign-key check."
                            QT_TRID_NOOP("gamehq.error.portable_import.database_foreign_key_failed"),
                            "The staged database failed its foreign-key check.");
                }
                if (ok) {
                    result.captures = captureCount;
                    result.games = gameCount;
                    result.watchedFolders = folderCount;
                    success = true;
                }
            }
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(connection);
    return success;
}

} // namespace

bool PortableProfileImporter::importProfile(const Options& options, Result& result, QString& error)
{
    result = {};
    error.clear();
    const QString sourceRoot = normalizedAbsolute(options.sourcePackageRoot);
    const QString destinationRoot = normalizedAbsolute(options.destinationDataRoot);
    QLockFile transactionLock(transactionPathFor(destinationRoot) + QStringLiteral(".lock"));
    transactionLock.setStaleLockTime(0);
    if (!transactionLock.tryLock(0)) {
        error = NativeText::get(
            //: Portable-profile import concurrency failure.
            //% "Another portable-profile import is already running."
            QT_TRID_NOOP("gamehq.error.portable_import.transaction_running"),
            "Another portable-profile import is already running.");
        return false;
    }
    const QFileInfo sourceInfo(sourceRoot);
    if (!sourceInfo.isDir() || sourceInfo.isSymLink()
        || !QFileInfo(sourceRoot + QStringLiteral("/portable.flag")).isFile()
        || !QFileInfo(sourceRoot + QStringLiteral("/GameHQ.exe")).isFile()
        || !QFileInfo(sourceRoot + QStringLiteral("/gamehq-data")).isDir()) {
        error = NativeText::get(
            //: Portable-profile import source validation failure.
            //% "Select a valid GameHQ portable package root."
            QT_TRID_NOOP("gamehq.error.portable_import.source_package_invalid"),
            "Select a valid GameHQ portable package root.");
        return false;
    }
    const QString canonicalData = QFileInfo(sourceRoot + QStringLiteral("/gamehq-data")).canonicalFilePath();
    if (canonicalData.isEmpty() || !isWithin(sourceInfo.canonicalFilePath(), canonicalData)) {
        error = NativeText::get(
            //: Portable-profile import source path safety failure.
            //% "The portable data directory escapes the selected package root."
            QT_TRID_NOOP("gamehq.error.portable_import.data_directory_escapes_package"),
            "The portable data directory escapes the selected package root.");
        return false;
    }
    if (isWithin(sourceRoot, destinationRoot) || isWithin(destinationRoot, sourceRoot)) {
        error = NativeText::get(
            //: Portable-profile import source and destination validation failure.
            //% "Source and destination profiles must be separate."
            QT_TRID_NOOP("gamehq.error.portable_import.source_destination_overlap"),
            "Source and destination profiles must be separate.");
        return false;
    }
    ImportTransaction transaction(destinationRoot, error);
    if (!transaction.recover(result))
        return false;
    if (!result.evidencePath.isEmpty())
        return true;
    if (!destinationIsEmpty(destinationRoot, error))
        return false;

    const QString sourceConfig = sourceRoot + QStringLiteral("/gamehq-data/config.json");
    const QString sourceDatabase = sourceRoot + QStringLiteral("/gamehq-data/gamehq.db");
    if (!QFileInfo(sourceDatabase).isFile()) {
        error = NativeText::get(
            //: Portable-profile import source validation failure; keep gamehq.db unchanged.
            //% "The portable profile has no gamehq.db."
            QT_TRID_NOOP("gamehq.error.portable_import.database_missing"),
            "The portable profile has no gamehq.db.");
        return false;
    }
    if (hasSqliteSidecars(sourceDatabase)) {
        error = NativeText::get(
            //: Portable-profile import source validation failure; keep gamehq.db unchanged.
            //% "The portable database cannot be staged."
            QT_TRID_NOOP("gamehq.error.portable_import.database_stage_failed"),
            "The portable database cannot be staged.");
        return false;
    }
    const QByteArray configHashBefore = QFileInfo::exists(sourceConfig)
        ? sha256File(sourceConfig, error) : QByteArray();
    if (!error.isEmpty())
        return false;
    const QByteArray databaseHashBefore = sha256File(sourceDatabase, error);
    if (!error.isEmpty())
        return false;

    if (!transaction.begin())
        return false;
    const QString& stageRoot = transaction.stagingDirectory();
    QJsonObject config;
    if (!readConfig(sourceConfig, config, error)
        || !rewriteConfig(config, sourceRoot, error)
        || !writeJson(stageRoot + QStringLiteral("/config.json"), config, error)
        || !QFile::copy(sourceDatabase, stageRoot + QStringLiteral("/gamehq.db"))) {
        if (error.isEmpty())
            error = NativeText::get(
                //: Portable-profile import filesystem failure.
                //% "The portable database cannot be staged."
                QT_TRID_NOOP("gamehq.error.portable_import.database_stage_failed"),
                "The portable database cannot be staged.");
        return false;
    }
    if (failAt(FailurePoint::AfterStaging, options.failurePoint, error)) {
        return false;
    }
    if (!rewriteDatabase(stageRoot + QStringLiteral("/gamehq.db"), sourceRoot,
                         stageRoot, destinationRoot, result, error)
        || failAt(FailurePoint::AfterDatabaseRewrite, options.failurePoint, error)) {
        return false;
    }

    const QByteArray configHashAfter = QFileInfo::exists(sourceConfig)
        ? sha256File(sourceConfig, error) : QByteArray();
    const QByteArray databaseHashAfter = sha256File(sourceDatabase, error);
    // A sidecar that appeared while staging also means the portable library is
    // no longer the consistent snapshot that was validated above.
    if (!error.isEmpty() || configHashBefore != configHashAfter
        || databaseHashBefore != databaseHashAfter
        || hasSqliteSidecars(sourceDatabase)) {
        if (error.isEmpty())
            error = NativeText::get(
                //: Portable-profile import integrity failure.
                //% "The portable source changed during import."
                QT_TRID_NOOP("gamehq.error.portable_import.source_changed"),
                "The portable source changed during import.");
        return false;
    }

    if (!stageReleaseTrustState(destinationRoot, sourceRoot + QStringLiteral("/gamehq-data"),
                                stageRoot, error)) {
        return false;
    }
    for (const QString& name : keptDestinationFiles(destinationRoot)) {
        if (!QFile::copy(destinationRoot + QLatin1Char('/') + name,
                         stageRoot + QLatin1Char('/') + name)) {
            error = NativeText::get(
                        //% "Cannot stage %1."
                        QT_TRID_NOOP("gamehq.error.portable_import.stage_file_failed"),
                        "Cannot stage %1.")
                .arg(name);
            return false;
        }
    }

    return transaction.publish(result, options.failurePoint);
}
