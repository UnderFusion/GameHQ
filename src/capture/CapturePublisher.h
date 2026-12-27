#pragma once

#include <QString>
#include <functional>

// Publishing a capture has to be all-or-nothing. Two things used to break that:
// the name was chosen with an exists-then-use test, so two encoder threads
// finishing in the same second could pick the same path, and the encoder wrote
// straight to that final path, so a crash, a full disk or simply being slow
// left a truncated image where the scanner would happily index it.
//
// A capture is therefore encoded into a "<final>.part" file this service
// exclusively owns, and only a rename makes it appear under its real name. The
// scanner ignores .part, so an unfinished capture is invisible until it is
// whole.
namespace CapturePublisher
{
// Extension of the file a capture is encoded into before it is published.
// Deliberately not one the capture scanner recognises.
extern const QString kPendingSuffix;

struct Reservation
{
    QString finalPath;     // where the finished capture will appear
    QString pendingPath;   // finalPath + kPendingSuffix, created and owned by us

    bool isValid() const { return !pendingPath.isEmpty(); }
};

// Reserves dir/<stamp><suffix>, appending _2, _3, ... on collision. The
// reservation is taken by creating the .part file exclusively, so two threads
// can never be handed the same name.
Reservation reserve(const QString& dir, const QString& stampFormat, const QString& suffix);

// Renames the finished .part onto its final name. On failure the .part stays
// where it is and nothing appears under the final name.
bool publish(const Reservation& reservation, QString* error = nullptr);

// Gives a reservation back after a failed encode.
void discard(const Reservation& reservation);

// Name of a file that belongs to an already reserved capture — a clip's
// thumbnail. Built from the reserved name, so the companion inherits the
// _2, _3 the reservation had to add and can never land on another capture's.
QString companionPath(const QString& finalPath, const QString& dir, const QString& suffix);

// Journal records bind each path to a stable file ID while writing, then
// to a full fingerprint after video finalization. Set once at startup,
// before any capture service runs. Without a journal the sweep deletes nothing.
void setOwnershipJournal(const QString& journalPath);
// A finalized export can be recovered after interruption before the rename.
// The journal records its identity, never just the destination name.
void markFinalized(const Reservation& reservation);
// Called only for a file with the exact finalized fingerprint. A rejected
// library commit leaves proof in the journal so the next attempt can retry.
using CommitRecovered = std::function<bool(const QString& path)>;
int recoverFinalized(const QString& root, bool publishFiles, const CommitRecovered& commit = {});
// Removes .part files under `root` older than `maxAgeSecs` — what a crash or a
// power cut leaves behind. Only files the ownership journal shows GameHQ
// reserved are candidates. Ambiguous records and potentially complete videos
// are kept, as are files this process is still writing. Any other
// .part under the root (a browser download, another app's) is left alone.
// Returns how many were removed.
int sweepStale(const QString& root, qint64 maxAgeSecs);
}
