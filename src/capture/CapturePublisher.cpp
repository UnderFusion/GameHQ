#include "capture/CapturePublisher.h"

#include "core/MediaIdentity.h"
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSet>

namespace CapturePublisher
{
const QString kPendingSuffix = QStringLiteral(".part");

namespace
{
// Enough room for a burst of captures inside one timestamp tick; past this
// something is wrong and failing is better than spinning.
constexpr int kMaxNameAttempts = 1000;

// Ownership of .part files. A capture root can be a shared folder such as
// Videos or Downloads, where other programs leave their own .part downloads,
// so the sweep may only ever delete files this journal proves GameHQ created.
// Every reservation is recorded before its path is handed out and dropped
// once it is published or discarded; `g_active` holds the ones this process
// is still writing, which the sweep never touches whatever their age.
QMutex g_mutex;
QString g_journalPath;
QSet<QString> g_active;
const QString kUnfinished = QStringLiteral("|pending:");

QString normalized(const QString& path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(path)).toLower();
}

QStringList readJournalLocked()
{
    QStringList entries;
    if (g_journalPath.isEmpty())
        return entries;
    QFile file(g_journalPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return entries;
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (!line.isEmpty())
            entries.append(line);
    }
    return entries;
}

void writeJournalLocked(const QStringList& entries)
{
    if (g_journalPath.isEmpty())
        return;
    QSaveFile file(g_journalPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        qWarning() << "Capture: could not write the pending-file journal" << g_journalPath;
        return;
    }
    for (const QString& entry : entries)
        file.write(entry.toUtf8() + '\n');
    if (!file.commit())
        qWarning() << "Capture: could not write the pending-file journal" << g_journalPath;
}

void recordReservation(const QString& pendingPath, const QString& identity)
{
    QMutexLocker lock(&g_mutex);
    g_active.insert(normalized(pendingPath));
    if (g_journalPath.isEmpty())
        return;
    QFile file(g_journalPath);
    const auto line = (QDir::fromNativeSeparators(pendingPath) + kUnfinished + identity).toUtf8() + '\n';
    if (!file.open(QIODevice::Append | QIODevice::Text) || file.write(line) != line.size())
        qWarning() << "Capture: could not record" << pendingPath << "in the pending-file journal";
}

bool removeAbandoned(const QString& path, const QString& identity)
{
#ifdef Q_OS_WIN
    if (identity.isEmpty() || !QDir::isAbsolutePath(path))
        return false;
    const auto native = QDir::toNativeSeparators(path);
    HANDLE source = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), DELETE | FILE_READ_ATTRIBUTES,
                                FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (source == INVALID_HANDLE_VALUE)
        return false;
    const auto close = qScopeGuard([&] { CloseHandle(source); });
    if (MediaIdentity::identity(source, false) != identity)
        return false;
    // A nonempty MP4 may have finished just before its final journal write
    // failed. Do not infer that the media is incomplete from the name.
    LARGE_INTEGER size{};
    if (path.endsWith(QStringLiteral(".mp4.part"), Qt::CaseInsensitive)
        && (!GetFileSizeEx(source, &size) || size.QuadPart != 0))
        return false;
    FILE_DISPOSITION_INFO disposition{TRUE};
    return SetFileInformationByHandle(source, FileDispositionInfo, &disposition, sizeof(disposition));
#else
    Q_UNUSED(path)
    Q_UNUSED(identity)
    return false;
#endif
}

// The reservation is no longer being written. A .part still on disk keeps its
// journal entry so a later sweep may clear it.
void releaseReservation(const QString& pendingPath, bool stillOnDisk)
{
    QMutexLocker lock(&g_mutex);
    const QString key = normalized(pendingPath);
    g_active.remove(key);
    if (stillOnDisk)
        return;
    QStringList entries = readJournalLocked();
    const qsizetype before = entries.size();
    entries.removeIf([&key](const QString& entry) { return normalized(entry.section(QLatin1Char('|'), 0, 0)) == key; });
    if (entries.size() != before)
        writeJournalLocked(entries);
}
}

void setOwnershipJournal(const QString& journalPath)
{
    QMutexLocker lock(&g_mutex);
    g_journalPath = journalPath;
}

Reservation reserve(const QString& dir, const QString& stampFormat, const QString& suffix)
{
    const QString stamp = QDateTime::currentDateTime().toString(stampFormat);
    for (int attempt = 1; attempt <= kMaxNameAttempts; ++attempt) {
        const QString name = attempt == 1
            ? stamp + suffix
            : stamp + QStringLiteral("_%1").arg(attempt) + suffix;
        const QString finalPath = dir + QLatin1Char('/') + name;
        if (QFile::exists(finalPath))
            continue;

        // NewOnly fails when the file already exists, and the check and the
        // creation are one operation. That is the whole point: the previous
        // exists()-then-write could hand the same name to two threads.
        QFile pending(finalPath + kPendingSuffix);
        if (!pending.open(QIODevice::NewOnly | QIODevice::WriteOnly)) {
            if (pending.exists() || QFile::exists(finalPath))
                continue;
            qWarning() << "Capture: reservation failed in" << dir << pending.errorString();
            return {};
        }
        const auto identity = MediaIdentity::snapshot(pending.fileName(), false);
        pending.close();
        // A previous writer may have published between the first existence
        // check and acquisition of the now-free pending name.
        if (QFile::exists(finalPath)) {
            QFile::remove(pending.fileName());
            continue;
        }
        recordReservation(pending.fileName(), identity);
        return { finalPath, pending.fileName() };
    }
    qWarning() << "Capture: could not reserve a capture name in" << dir;
    return {};
}

bool publish(const Reservation& reservation, QString* error)
{
    if (!reservation.isValid()) {
        if (error)
            *error = QStringLiteral("no capture file was reserved");
        return false;
    }
    QFile pending(reservation.pendingPath);
    // rename() refuses to clobber, which is what we want: the final name was
    // reserved for this capture and nothing else may have taken it.
    if (!pending.rename(reservation.finalPath)) {
        if (error)
            *error = pending.errorString();
        // The drive may have gone offline. A failed stat is not evidence
        // that this reservation's recovery record can be retired.
        releaseReservation(reservation.pendingPath, true);
        return false;
    }
    releaseReservation(reservation.pendingPath, false);
    return true;
}

void discard(const Reservation& reservation)
{
    if (!reservation.isValid())
        return;
    if (QFile::exists(reservation.pendingPath) && !QFile::remove(reservation.pendingPath))
        qWarning() << "Capture: could not remove the unfinished" << reservation.pendingPath;
    releaseReservation(reservation.pendingPath, QFileInfo::exists(reservation.pendingPath));
}

QString companionPath(const QString& finalPath, const QString& dir, const QString& suffix)
{
    if (finalPath.isEmpty())
        return {};
    return dir + QLatin1Char('/') + QFileInfo(finalPath).completeBaseName() + suffix;
}

void markFinalized(const Reservation& reservation)
{
    QMutexLocker lock(&g_mutex);
    const auto key = normalized(reservation.pendingPath);
    if (g_journalPath.isEmpty() || !g_active.contains(key)
        || !key.endsWith(QStringLiteral(".mp4.part")))
        return;
    const auto identity = MediaIdentity::snapshot(reservation.pendingPath);
    if (identity.isEmpty())
        return;
    auto entries = readJournalLocked();
    for (auto& entry : entries) {
        if (normalized(entry.section(QLatin1Char('|'), 0, 0)) == key
            && entry.endsWith(kUnfinished + MediaIdentity::snapshot(reservation.pendingPath, false))) {
            entry = reservation.pendingPath + QLatin1Char('|') + identity;
            writeJournalLocked(entries);
            break;
        }
    }
}

int recoverFinalized(const QString& root, bool publishFiles, const CommitRecovered& commit)
{
    if (root.isEmpty())
        return 0;
    QStringList entries;
    QSet<QString> active;
    {
        QMutexLocker lock(&g_mutex);
        entries = readJournalLocked();
        active = g_active;
    }
    const QString prefix = normalized(root) + QLatin1Char('/');
    int count = 0;
    QSet<QString> completed;
    const auto recover = [&](const QString& entry) {
        const auto parts = entry.split(QLatin1Char('|'));
        if (parts.size() != 2 || parts.last().isEmpty() || entry.contains(kUnfinished))
            return false;
        const QString path = parts.first();
        const QString key = normalized(path);
        if (!key.startsWith(prefix) || !key.endsWith(QStringLiteral(".mp4.part"))
            || active.contains(key) || !QDir::isAbsolutePath(path))
            return false;
        const QString final = path.chopped(kPendingSuffix.size());
        // A crash or failed database write after the rename may leave only
        // the final path. Its identity must still match the journal exactly.
        const bool published = !QFileInfo::exists(path);
        const QString candidate = published ? final : path;
        const QFileInfo info(candidate);
        if (!info.isFile() || !info.size() || (!published && QFileInfo::exists(final))
            || normalized(info.canonicalFilePath()) != normalized(candidate))
            return false;
#ifdef Q_OS_WIN
        // Deny replacement or writes between identity check and rename.
        const auto native = QDir::toNativeSeparators(candidate);
        HANDLE source = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),
                                    FILE_READ_ATTRIBUTES | (published ? 0 : DELETE),
                                    FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (source == INVALID_HANDLE_VALUE)
            return false;
        const auto close = qScopeGuard([&] { CloseHandle(source); });
        if (MediaIdentity::identity(source, true) != parts.last())
            return false;
        if (!publishFiles)
            return true;
        if (!published) {
            const QString target = QDir::toNativeSeparators(final);
            const auto bytes = DWORD(target.size() * sizeof(wchar_t));
            QByteArray storage(int(sizeof(FILE_RENAME_INFO) + bytes), '\0');
            auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(storage.data());
            rename->FileNameLength = bytes;
            memcpy(rename->FileName, target.utf16(), bytes);
            if (!SetFileInformationByHandle(source, FileRenameInfo, rename, DWORD(storage.size())))
                return false;
        }
        return !commit || commit(final);
#else
        Q_UNUSED(publishFiles)
        return false;
#endif
    };
    for (const auto& entry : entries) {
        if (!completed.contains(entry) && recover(entry)) {
            ++count;
            completed.insert(entry);
        }
    }
    if (publishFiles && count) {
        // Never hold the journal lock while probing a drive or notifying
        // the library. Merge only confirmed records into the latest state.
        QMutexLocker lock(&g_mutex);
        auto current = readJournalLocked();
        if (current.removeIf([&](const QString& entry) { return completed.contains(entry); }))
            writeJournalLocked(current);
    }
    return count;
}

int sweepStale(const QString& root, qint64 maxAgeSecs)
{
    if (root.isEmpty() || !QFileInfo::exists(root))
        return 0;

    QMutexLocker lock(&g_mutex);
    if (g_journalPath.isEmpty())
        return 0;   // no proof of ownership, so nothing may be deleted

    const QString rootPrefix = normalized(root) + QLatin1Char('/');
    const QDateTime now = QDateTime::currentDateTime();
    const QString pendingSuffix = kPendingSuffix.toLower();
    const QStringList entries = readJournalLocked();
    QStringList kept;
    int removed = 0;
    for (const QString& entry : entries) {
        const QString path = entry.section(QLatin1Char('|'), 0, 0);
        const QString key = normalized(path);
        if (!key.startsWith(rootPrefix) || g_active.contains(key)
            || !entry.contains(kUnfinished)) {
            // Only successful publication may retire a finalized record.
            // Legacy path-only records cannot prove ownership.
            kept.append(entry);   // another root's, or still being written
            continue;
        }
        if (!key.endsWith(pendingSuffix))
            continue;   // never a reservation: drop the entry, keep the file
        const QFileInfo info(path);
        if (!info.exists() || info.isSymLink() || !info.isFile()
            || normalized(info.canonicalFilePath()) != key) {
            kept.append(entry);
            continue;
        }
        if (info.lastModified().secsTo(now) < maxAgeSecs) {
            kept.append(entry);   // another instance may still be encoding it
            continue;
        }
        const auto identity = entry.section(kUnfinished, 1);
        if (removeAbandoned(path, identity)) {
            ++removed;
        } else {
            kept.append(entry);
        }
    }
    if (kept.size() != entries.size())
        writeJournalLocked(kept);
    if (removed > 0)
        qInfo() << "Capture: removed" << removed << "unfinished capture file(s) under" << root;
    return removed;
}
}
